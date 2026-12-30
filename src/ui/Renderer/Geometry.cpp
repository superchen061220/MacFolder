#include "ui/Renderer/Geometry.h"
#include <cmath>
#include <algorithm>

namespace mf::drawing {
using Microsoft::WRL::ComPtr;

// ---- D77c（2026-10-25）：设置面板两个滑块的**唯一换算点** ----
//   三处合成点（面板贴图 / 形变期逐帧玻璃 / 收起块贴图）共用，别各写一份（KI-102 纪律）。
//   白纱只乘令牌的 alpha，不动颜色 —— 令牌仍是观感的唯一真源。
theme::GlassLook LookForInput(const RenderInput& in) {
  theme::GlassLook look = theme::LookForStrengthAndBlur(in.glassStrength, in.backdropBlur);
  look.tint.top.a *= in.veilStrength;
  look.tint.bottom.a *= in.veilStrength;
  return look;
}

D2D1_RECT_F ToLocal(const RECT& r, const RECT& origin) {
  return RectF((float)(r.left - origin.left), (float)(r.top - origin.top),
               (float)(r.right - origin.left), (float)(r.bottom - origin.top));
}

// D59：浮点矩形版（容器的收敛几何是小数，不能再经整数 `RECT` 中转 —— 那会重新引入取整台阶）
D2D1_RECT_F ToLocalF(const D2D1_RECT_F& r, const RECT& origin) {
  return RectF(r.left - (float)origin.left, r.top - (float)origin.top,
               r.right - (float)origin.left, r.bottom - (float)origin.top);
}
D2D1_ROUNDED_RECT RoundedLocal(const RECT& r, const RECT& origin, float radius) {
  return D2D1::RoundedRect(ToLocal(r, origin), radius, radius);
}

// ---- 2026-10-22 iOS 26：背板"内容戳" ----
//   为什么不能只比指针：抓帧缓冲跨帧复用（同一个 shared_ptr 原地更新），
//   指针不变而像素会变 ⇒ 只比指针会一直复用旧玻璃，桌面换了背景却还是老样子。
//   为什么不用全图哈希：580×492×4 = 1.1MB，每帧算一遍比合成玻璃还贵。
//   取 4×4 稀疏采样：漏检的可能只有"整屏只有一小块变化且不落在采样点上"，
//   而那种变化下一帧窗口一变形就会触发重建。
uint32_t BackdropStamp(const BackdropInput& bd) {
  if (!bd.valid()) return 0;
  uint32_t h = 2166136261u;
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      const int x = (bd.w - 1) * i / 3;
      const int y = (bd.h - 1) * j / 3;
      const uint8_t* p = bd.bgra + (size_t)y * (size_t)bd.stride + (size_t)x * 4;
      h = (h ^ p[0]) * 16777619u;
      h = (h ^ p[1]) * 16777619u;
      h = (h ^ p[2]) * 16777619u;
    }
  }
  return h;
}

// 2026-10-25 整理：把玻璃背板贴到窗口坐标并用指定几何裁剪。
//   原先"建位图 / 算 dest / PushLayer / DrawBitmap"这一串在面板与收起块两处各写一遍。
//   ⚠ 调用方必须先把变换设为 Identity（背板是屏幕真实像素，不能跟着 xf 缩放）；
//     本函数不恢复变换 —— 两条路径的恢复点不同（xf / fillXf），由调用方自己决定。
bool DrawBackdropBitmap(ID2D1RenderTarget* rt, const BackdropInput& bd, const RECT& origin,
                        ID2D1Geometry* clip) {
  if (!rt || !clip || !bd.valid()) return false;
  const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  ComPtr<ID2D1Bitmap> bmp;
  if (FAILED(rt->CreateBitmap(D2D1::SizeU((UINT32)bd.w, (UINT32)bd.h), bd.bgra,
                              (UINT32)bd.stride, props, bmp.GetAddressOf()))) {
    return false;
  }
  ComPtr<ID2D1Layer> layer;
  if (FAILED(rt->CreateLayer(nullptr, layer.GetAddressOf()))) return false;
  const D2D1_RECT_F dest =
      RectF((float)(bd.screenRect.left - origin.left), (float)(bd.screenRect.top - origin.top),
            (float)(bd.screenRect.right - origin.left), (float)(bd.screenRect.bottom - origin.top));
  const D2D1_RECT_F src = RectF(0.0f, 0.0f, (float)bd.w, (float)bd.h);
  rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip), layer.Get());
  rt->DrawBitmap(bmp.Get(), dest, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src);
  rt->PopLayer();
  return true;
}

// ---- Apple 控制中心对齐试验（2026-10-22）----
// 连续圆角（squircle）：D2D 只有圆弧圆角，Apple 的"连续曲率"角在 45° 处更"满"。
//   做法：把每个角按超椭圆采样成折线（16 段/角，1px 内足够平滑），再闭合。
//   p=0.5 ⇒ |cos|^0.5 / |sin|^0.5，是 n=4 的超椭圆（squircle）。
//   ⚠ 只在 `glassStyle=AppleFolder` 时使用；默认路径仍走 RoundedRectangle，
//     既有像素断言与命中测试不受影响（拍板后再统一）。
ComPtr<ID2D1PathGeometry> MakeSquirclePath(ID2D1Factory* factory, const D2D1_RECT_F& r,
                                           float radius) {
  if (!factory) return nullptr;
  const float w = r.right - r.left;
  const float h = r.bottom - r.top;
  if (w <= 0.0f || h <= 0.0f) return nullptr;
  const float rad = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
  if (rad <= 0.5f) return nullptr;
  ComPtr<ID2D1PathGeometry> geo;
  if (FAILED(factory->CreatePathGeometry(geo.GetAddressOf()))) return nullptr;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geo->Open(sink.GetAddressOf()))) return nullptr;
  sink->SetFillMode(D2D1_FILL_MODE_WINDING);

  constexpr float kPi = 3.14159265358979323846f;
  // 与 GlassShader / Theme.h 使用同一超椭圆指数（默认 4.5），避免阴影或描边在四角切入玻璃本体。
  const float power = theme::Geometry{}.squirclePower;
  const float kP = (power > 2.001f) ? (2.0f / power) : 1.0f;
  constexpr int kN = 16;       // 每角采样段数
  auto pt = [&](float cx, float cy, float ang) {
    const float c = std::cos(ang), s = std::sin(ang);
    const float x = cx + rad * (c < 0.0f ? -1.0f : 1.0f) * std::pow(std::fabs(c), kP);
    const float y = cy + rad * (s < 0.0f ? -1.0f : 1.0f) * std::pow(std::fabs(s), kP);
    return D2D1::Point2F(x, y);
  };

  sink->BeginFigure(D2D1::Point2F(r.left + rad, r.top), D2D1_FIGURE_BEGIN_FILLED);
  sink->AddLine(D2D1::Point2F(r.right - rad, r.top));
  for (int i = 1; i <= kN; ++i) {
    sink->AddLine(pt(r.right - rad, r.top + rad, 1.5f * kPi + 0.5f * kPi * (float)i / (float)kN));
  }
  sink->AddLine(D2D1::Point2F(r.right, r.bottom - rad));
  for (int i = 1; i <= kN; ++i) {
    sink->AddLine(pt(r.right - rad, r.bottom - rad, 0.5f * kPi * (float)i / (float)kN));
  }
  sink->AddLine(D2D1::Point2F(r.left + rad, r.bottom));
  for (int i = 1; i <= kN; ++i) {
    sink->AddLine(pt(r.left + rad, r.bottom - rad, 0.5f * kPi + 0.5f * kPi * (float)i / (float)kN));
  }
  sink->AddLine(D2D1::Point2F(r.left, r.top + rad));
  for (int i = 1; i <= kN; ++i) {
    sink->AddLine(pt(r.left + rad, r.top + rad, kPi + 0.5f * kPi * (float)i / (float)kN));
  }
  sink->EndFigure(D2D1_FIGURE_END_CLOSED);
  if (FAILED(sink->Close())) return nullptr;
  return geo;
}

// ---- D53b：本帧是否处在**收起端的过冲区**（progress > 1 ⇒ morphT = 1−progress < 0）----
//   ⚠ 为什么必须单独认它（这是一处**我引入、用户当场发现**的缺陷，如实留痕）：
//     D53 让 progress 可以 >1（为了让过冲上屏），收起方向于是出现 `morphT < 0` 的帧。
//     而两处形变判据写的都是 `morphT > 0` ⇒ 这些帧被**踢出形变路径**、落到
//     "MA/MB = 恒等"的兜底分支 ⇒ 内容按**原始 layout 坐标**画、容器退回"面板铺满窗口"
//     ⇒ 实测 `collapse-p010`（93×93 窗口）里画的是**被裁掉的面板条目名与图标**
//     （用户上报的"收起时内部位置一瞬间偏移"）。
//   ⇒ 收起端的过冲**必须仍走形变路径**：`morphT = clamp(·,0,1) = 0` ⇒ 内容 = 收起端
//     （微预览 + 标签），`MA = mkMap(收起包围盒)` ⇒ 随窗口**等比**缩放（只是整体小一点点），
//     容器也随之收敛到块（圆角半径同源）⇒ 全程都是"收起态在呼吸"。
//   ⚠ 判据用 `morphT < 0`（严格小于）而不是 `<= 0`：两趟路径（blockPass/panelPass）**不设**
//     morphT（保持 0），若用 `<=` 会把它们的容器也误收敛到块（实测过这个方向，是错的）。
bool IsCollapseOvershoot(const RenderInput& in) {
  return in.morphReversed && in.morphT < 0.0;
}

// ---- B7b-4a（2026-10-28）：外投影 = 多层圆角描边（整条落在容器外）----
//   为什么是"描边"而不是模糊位图：每层的中线 = 外沿 − 半步长，笔宽 = 步长
//   ⇒ 覆盖区间恰好是 [i·step, (i+1)·step]（**全在容器外**）⇒ 不需要推层裁剪，
//     也绝不可能压到玻璃边缘上。压上去的观感是"玻璃边缘发黑"，最容易被当成脏。
//
// ---- 2026-10-31（用户：「外部一圈阴影要更柔和自然或去掉，避免突兀」）----
//   修前是 7 层、baseAlpha 0.26、剖面 (1−t)^1.6 ⇒ 实测观感是"一圈灰边"：
//     · 层数太少（7 层 / 15px 带宽 ⇒ 每层 2.1px）⇒ 层与层的台阶在浅色壁纸上肉眼可见；
//     · 近边 alpha 0.22 太高 ⇒ 紧贴玻璃那圈最浓，像描边而不像投影；
//     · 剖面幂 1.6 让"最外层仍留 3%" ⇒ 外缘有一条能看见的边界线。
//   ⇒ 层数 7→14（每层 ≈1px，台阶被抗锯齿吃掉）、近边 alpha 0.26→0.13、
//     剖面幂 1.6→2.2（外缘更快归零）。**不动**"整条落在容器外"这条硬契约。
void DrawOuterShadow(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                     const D2D1_RECT_F& base, float rx, float ry, float margin) {
  if (!rt || !brush || margin <= 0.0f || base.right <= base.left || base.bottom <= base.top) return;

  ComPtr<ID2D1Factory> factory;
  rt->GetFactory(factory.GetAddressOf());
  const float avgR = 0.5f * (rx + ry);
  const bool useSquircle = (factory != nullptr && std::fabs(rx - ry) < 1.0f && avgR > 1.0f);

  auto strokeRing = [&](float cLeft, float cTop, float cRight, float cBottom,
                        float strokeW, float alpha) {
    if (alpha <= 0.0005f || strokeW <= 0.05f) return;
    const D2D1_RECT_F r = RectF(base.left - cLeft, base.top - cTop,
                                base.right + cRight, base.bottom + cBottom);
    // 半径增量按四边最小外扩量折减，确保 n=4.5 超椭圆 45° 角部描边内缘全程严格落在玻璃之外。
    const float cMin = std::min({cLeft, cTop, cRight, cBottom});
    const float rGrow = std::max(0.0f, cMin * 0.85f);
    brush->SetColor(RgbaF(0.0f, 0.0f, 0.0f, alpha));
    if (useSquircle) {
      ComPtr<ID2D1PathGeometry> geo = MakeSquirclePath(factory.Get(), r, avgR + rGrow);
      if (geo) {
        rt->DrawGeometry(geo.Get(), brush, strokeW);
        return;
      }
    }
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, rx + rGrow, ry + rGrow);
    rt->DrawRoundedRectangle(rr, brush, strokeW);
  };

  // ---- 苹果原生双层方向性超椭圆悬浮投影（所有层级统一使用与玻璃同源的超椭圆路径，绝不侵入四角）----
  // 层 1：紧贴超椭圆外缘的精致接触阴影（底部略厚，严格位于玻璃轮廓之外）
  const float contactSpan = std::min(margin * 0.22f, 2.2f);
  if (contactSpan >= 0.4f) {
    const float sw0 = contactSpan * 0.45f;
    const float sw1 = contactSpan * 0.55f;
    const float minC0 = 0.57f * sw0 + 0.40f;
    const float maxC0 = std::max(minC0, margin - sw0 * 0.5f);
    const float c0 = std::min(maxC0, minC0);
    const float c0B = std::min(maxC0, c0 + sw0 * 0.20f);
    strokeRing(c0, c0, c0, c0B, sw0, 0.115f);

    const float minC1 = 0.57f * sw1 + 0.40f;
    const float maxC1 = std::max(minC1, margin - sw1 * 0.5f);
    const float c1Side = std::min(maxC1, std::max(minC1, c0 + sw0 * 0.5f + sw1 * 0.5f));
    const float c1Top = std::min(maxC1, std::max(minC1, c0 + sw0 * 0.35f + sw1 * 0.5f));
    const float c1Bot = std::min(maxC1, std::max(minC1, c0B + sw0 * 0.5f + sw1 * 0.65f));
    strokeRing(c1Side, c1Top, c1Side, c1Bot, sw1, 0.068f);
  }

  // 层 2：向下偏向扩散的柔和环境投影（同样走超椭圆路径，彻底避免圆角矩形在四角切进超椭圆玻璃）
  constexpr int kLayers = 12;
  const float step = margin / (float)kLayers;
  constexpr float kAmbientAlpha = 0.095f;
  const float minC = 0.57f * step + 0.45f;
  const float maxBottom = std::max(minC, margin - step * 0.5f);
  const float maxSide = std::max(minC, std::min(maxBottom, margin * 0.78f - step * 0.5f));
  const float maxTop = std::max(minC, std::min(maxBottom, margin * 0.55f - step * 0.5f));
  for (int i = 0; i < kLayers; ++i) {
    const float u = (kLayers > 1) ? ((float)i / (float)(kLayers - 1)) : 1.0f;
    const float cBottom = minC + (maxBottom - minC) * u;
    const float cSide = minC + (maxSide - minC) * u;
    const float cTop = minC + (maxTop - minC) * u;
    const float t = (float)(i + 1) / (float)kLayers;
    const float a = kAmbientAlpha * std::pow(1.0f - t, 2.35f);
    if (a <= 0.0005f) continue;
    strokeRing(cSide, cTop, cSide, cBottom, step, a);
  }
}

}  // namespace mf::drawing
