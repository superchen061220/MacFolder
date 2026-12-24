// MacFolder · ui/Renderer.cpp
// B4 切片 2 实现。材质口径见 Renderer.h 头部（逐条对应 UI-v3 §3.1/§5 的 token）。
//
// 渲染路径（实测决定，勿凭猜改）：
//   `IWICImagingFactory::CreateBitmap(GUID_WICPixelFormat32bppPBGRA)` →
//   `ID2D1Factory::CreateWicBitmapRenderTarget(format=B8G8R8A8_UNORM, alpha=PREMULTIPLIED)`
//   → 画 → `IWICBitmap::Lock` 取回像素。
//   为什么不用 `ID2D1DCRenderTarget` + 自建 DIB：DC 目标对"预乘 alpha"的支持在各版本上行为不一，
//   而 B1 已经踩过"GDI 不写 alpha"（KI-056）。WIC 位图目标明确支持 PREMULTIPLIED，且与随后的
//   PNG 编码共用同一个 WIC 工厂。**渲染目标 DPI 固定 96**：本渲染器一切坐标都用**物理像素**
//   （LayoutResult 也是物理像素），DIP 常量在这里按 dpi/96 手工换算，保证只有一套坐标系。

#include "ui/Renderer.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace mf {
double animNowMsForTest() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace mf

// D70（2026-10-23）：玻璃体不透明度（三处合成点共用：面板贴图 / 形变期逐帧玻璃 / 收起块贴图）。
//   有背板时 ComposeGlass 的 alpha = 此值（0.85 = 85% 模糊背景 + 15% 真透，用户裁定"背景不透明"打回）。
static constexpr float kGlassBodyOpacity = 0.85f;   // 默认档（RenderInput::glassOpacity 的默认值）
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "ui/GlassShader.h"
#include "ui/Material.h"
#include "ui/Theme.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")

using Microsoft::WRL::ComPtr;

namespace mf {
namespace {

// ---- D77c（2026-10-25）：设置面板两个滑块的**唯一换算点** ----
//   三处合成点（面板贴图 / 形变期逐帧玻璃 / 收起块贴图）共用，别各写一份（KI-102 纪律）。
//   白纱只乘令牌的 alpha，不动颜色 —— 令牌仍是观感的唯一真源。
static theme::GlassLook LookForInput(const RenderInput& in) {
  theme::GlassLook look = theme::LookForStrengthAndBlur(in.glassStrength, in.backdropBlur);
  look.tint.top.a *= in.veilStrength;
  look.tint.bottom.a *= in.veilStrength;
  return look;
}

D2D1_COLOR_F Rgba(int r, int g, int b, float a) {
  return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}
D2D1_COLOR_F RgbaF(float r, float g, float b, float a) { return D2D1::ColorF(r, g, b, a); }
D2D1_RECT_F RectF(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }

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
  constexpr float kP = 0.5f;   // 超椭圆指数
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
inline bool IsCollapseOvershoot(const RenderInput& in) {
  return in.morphReversed && in.morphT < 0.0;
}

// ---- B7b-3b/3c（2026-10-28）：气泡的**唯一几何口径**（DIP）----
//   量测（MeasureBubble）、出图（RenderBubble）、以及产品侧的落位（BubbleWindow::PlaceFor）
//   都从这里取，别在调用点写死数字 —— 否则"量出来 40px 高、画出来 44px 高"会裁掉描边。
constexpr float kBubbleFontDip = 12.0f;    // 字号（与条目名的 11 DIP 刻意不同：气泡要更"短促"）
constexpr float kBubbleLineDip = 17.0f;    // 单行行高（1.42×字号，比名称行略松：气泡只有一行）
constexpr float kBubblePadXDip = 10.0f;    // 文本左/右内边距
constexpr float kBubblePadYDip = 6.0f;     // 文本上/下内边距
constexpr float kBubbleRadiusDip = 10.0f;  // 圆角
//   ⚠ 气泡**不是玻璃**（D74 无背板口径不变）：不采样背板、不做透镜/色散。
//     一层高不透明度底 + 1px 描边 —— 它要在**任何**壁纸/窗口上都可读，而玻璃做不到这一点。

// ---- 2026-11-01（KI-282）：图标缓存与失败冷却表的**容量上限** ----
//   修前只在 DPI 换档 / Shutdown 清空 ⇒ 长时间浏览多个文件夹时条目无界累积：
//   120dpi 下每张 ≈36KB（2× 绘制尺寸，见 getIcon 的说明），3000 项 ≈100MB，
//   直接击穿 A4 的 40MB 工作集预算（同文件的 `textLayoutCache` 早有 512 上限作对照）。
//   取舍：用"上限 + 整体清空"而不是 LRU —— 清空的实际代价只是当前可见的 9~20 张重解码
//   （一次几十毫秒），而 LRU 要额外维护双向链表 + 迭代器，在"单文件夹几十项"的场景不划算。
constexpr size_t kMaxIconCacheEntries = 512;
constexpr size_t kMaxIconFailEntries = 512;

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
  const int kLayers = 14;
  const float step = margin / (float)kLayers;
  const float baseAlpha = 0.13f;
  for (int i = 0; i < kLayers; ++i) {
    const float out = step * (float)(i + 1);
    const float c = out - step * 0.5f;
    const D2D1_ROUNDED_RECT rr =
        D2D1::RoundedRect(RectF(base.left - c, base.top - c, base.right + c, base.bottom + c),
                          rx + c, ry + c);
    const float t = (float)(i + 1) / (float)kLayers;
    brush->SetColor(RgbaF(0.0f, 0.0f, 0.0f, baseAlpha * std::pow(1.0f - t, 2.2f)));
    rt->DrawRoundedRectangle(rr, brush, step);
  }
}

}  // namespace

struct Renderer::Impl {
  ComPtr<ID2D1Factory1> d2d;
  ComPtr<IDWriteFactory> dwrite;
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IDWriteTextFormat> nameFormat;
  ComPtr<IDWriteTextFormat> emptyFormat;
  ComPtr<IDWriteTextFormat> badgeFormat;
  ComPtr<IDWriteTextFormat> labelFormat;   // B4k：收起态标签（块下自定义名）
  std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap>> iconCache;
  // 2026-10-28（P0-2）：图标解码**失败**的负缓存。
  //   为什么必须有：`getIcon` 在条目绘制路径上每帧被调（形变期 + 收起态微预览 + 面板条目），
  //   失败时原先什么也不记 —— 于是一个坏/被占用的 PNG 会变成"每帧重新 WIC 解码 + 每帧一条
  //   Warn 日志"，而 `Log::Write` 每条都 fflush ⇒ 一段动画 300~400 次解码 + 同量级磁盘刷写
  //   （实测单帧 2.0ms → 5ms+，日志几十 MB）。
  //   retryAt：失败后 3s 才允许重试（图标可能正被杀软短暂锁住/刚重新生成）。
  std::unordered_map<std::wstring, uint64_t> iconFailRetryAt;
  int cachedFormatScale = -1;   // 字号随 DPI 变 → 缩放档变化时重建 TextFormat
  // KI-289：图标解码 + 缓存（实现在本文件；RenderPass 的 lambda 与预热路径共用它）
  ComPtr<ID2D1Bitmap> GetIconCached(ID2D1RenderTarget* rt, float scale, const std::wstring& path);

  // ---- B7c 热点①（2026-10-20）：WIC 目标位图 + D2D render target 按**尺寸**复用 ----
  //   原先每帧 `wic->CreateBitmap` + `CreateWicBitmapRenderTarget`（各一次 COM 对象创建）。
  //   尺寸不变时可以整帧复用；尺寸变（动画中逐帧变）时重建。
  //   ⚠ `iconCache` 里的位图由 `rt->CreateBitmapFromWicBitmap` 创建、依附于 rt
  //     ⇒ 重建 rt 时必须整体 clear（否则跨 rt 复用，行为未定义）。
  ComPtr<IWICBitmap> target;
  ComPtr<ID2D1RenderTarget> rt;
  int cachedW = 0;
  int cachedH = 0;

  // ---- B7b-3b/3c（2026-10-28）：气泡专用槽位（**不复用上面那对**）----
  //   为什么必须分开：上面那对按"面板尺寸"复用，气泡尺寸完全不同 ⇒ 共用一个槽位会让
  //   面板的 rt 在"气泡弹出/消失"时各重建一次（一次 ~0.3ms + 位图重分配）。
  //   所以这里独立一对，气泡自身的尺寸也按"尺寸不变即复用"。
  ComPtr<IDWriteTextFormat> bubbleFormat;
  int bubbleFormatScale = -1;
  ComPtr<IWICBitmap> bubbleTarget;
  ComPtr<ID2D1RenderTarget> bubbleRt;
  int bubbleW = 0;
  int bubbleH = 0;

  // ---- B7c 热点②（2026-10-20）：条目名 `IDWriteTextLayout` 复用 ----
  // 为什么可以缓存（实测前提，勿凭猜改）：形变期名称框的**宽高与行距在整段动画里是常量** ——
  //   `nameW = cellW − 8·scale`、`nameLines = NameLineCapacity(...)`、`shrink = avail/need`
  //   全部只依赖 layout/DPI，而**动画期间变的是绘制位置**（`nameBoxAt` 的 x/y 随 mt 插值），
  //   不是文本布局参数。故同一 (文本, 格式, 宽, 高, 行距) 的 layout 每帧都是逐字节等价的对象。
  // 失效条件（缺一个就会画错）：`cachedFormatScale` 变了（字号档变化 ⇒ 上面四个格式被 Reset）
  //   必须整体 clear —— 否则 layout 仍持有**已失效的 TextFormat**，画面会停在旧字号上。
  // 键里带"行距"而不只带宽高：行距由 shrink 派生，shrink 又依赖图标尺寸/DPI。
  struct TextLayoutKey {
    std::wstring text;
    int kind = 0;        // 0 = 条目名（nameFormat）· 1 = 收起态标签（labelFormat）
    int w = 0, h = 0;    // 取整后的像素宽高（布局只认浮点，但同一档内的亚像素差异不影响排版）
    int spacing = 0;     // 行距取整（kNameLineDip * scale * shrink）
    bool operator==(const TextLayoutKey& o) const {
      return kind == o.kind && w == o.w && h == o.h && spacing == o.spacing && text == o.text;
    }
  };
  struct TextLayoutKeyHash {
    size_t operator()(const TextLayoutKey& k) const {
      size_t h = std::hash<std::wstring>()(k.text);
      h = h * 1315423911u + (size_t)k.kind;
      h = h * 1315423911u + (size_t)k.w;
      h = h * 1315423911u + (size_t)k.h;
      h = h * 1315423911u + (size_t)k.spacing;
      return h;
    }
  };
  std::unordered_map<TextLayoutKey, ComPtr<IDWriteTextLayout>, TextLayoutKeyHash> textLayoutCache;

  // ---- 2026-10-22：样板镜面层缓存（Avenra computeSpecular）----
  ComPtr<ID2D1Bitmap> specularBmp;
  int specularW = 0;
  int specularH = 0;
  float specularRadius = 0.0f;
  // 收起态 tile 单独一份（尺寸与面板不同，避免来回切换时反复重建）
  ComPtr<ID2D1Bitmap> specularTileBmp;
  int specularTileW = 0;
  int specularTileH = 0;
  float specularTileRadius = 0.0f;

  // ---- 2026-10-22 iOS 26：整块玻璃贴图缓存 ----
  //   为什么必须缓存：透镜是逐像素的（每像素一次 p-范数 + 3 次双线性采样），
  //   展开动画期间窗口每帧变形 ⇒ 若每帧重算，光玻璃就吃掉整个 16.7ms 预算。
  //   做法：**按终态面板几何**算一张，动画期把它缩放画进当前容器矩形。
  //     玻璃变小 ⇒ 折射带按比例变窄，这在物理上也是对的（小玻璃的边缘透镜本来就浅）。
  //   失效条件（缺一个就会看到旧内容/旧形状）：
  //     · 面板尺寸或圆角变了（布局/DPI 变化）
  //     · 折射强度变了（设置滑块）
  //     · **背板内容变了**（桌面刷新）—— 用稀疏采样戳，不能只看指针：
  //       抓帧缓冲是复用的，指针不变而内容会变。
  ComPtr<ID2D1Bitmap> plateBmp;

  // ---- D72（2026-10-23）：形变期玻璃**重组缓存** ----
  //   实测（MF_TRACE_COMPOSE）：275² 合成 3.65ms/帧，而大窗口末段容器每帧只变 1px ——
  //   逐帧重合成把自走循环工作顶过 8.33ms 合成边界（D54 抖动 50%、间隔锁 16.7ms）。
  //   ⇒ 尺寸变 ≥8px / 半径变 ≥4px / 观感变 才重合成；命中帧把缓存位图**缩放**画到当前矩形
  //   （≤8px/275 ≈ 3% 的边带缩放，运动中不可辨）。⚠ 有背板时缩放会错位背板采样 ——
  //   D71 后产品无背板（hasBg=false），恢复背板（GPU 批次）时本缓存必须重审。
  ComPtr<ID2D1Bitmap> morphBmp;
  int morphW = 0, morphH = 0;
  float morphRadius = -1.0f;
  float morphStrength = -1.0f, morphBlur = -1.0f;
  // D77f（2026-10-27）：opacity / veil **必须进缓存键**，否则滑块改了贴图不重建 ⇒
  //   "接了线但没效果"（上一轮就是这样：三个缓存键都只看 strength/blur/seq）。
  float morphOpacity = -1.0f, morphVeil = -1.0f;
  int plateW = 0;
  int plateH = 0;
  float plateRadiusPx = 0.0f;
  float plateStrength = -1.0f;
  float plateBlur = -1.0f;      // D67：blur 也进缓存键（否则拖滑块贴图不更新）
  float plateOpacity = -1.0f;   // D77f：同上（不透明度滑块）
  float plateVeil = -1.0f;      // D77f：同上（白纱滑块）
  uint32_t plateStamp = 0;
  uint64_t plateSeq = 0;      // 背板序号（精确失效判据，见 RenderInput::backdropSeq）
  RECT plateScreen{};

  // ---- D66（2026-10-22）：收起块的玻璃贴图（**独立缓存**，不与面板贴图抢槽位）----
  //   为什么要单独一份：收起/展开动画里面板贴图按"面板尺寸"缓存复用（形变期一帧都不能重建），
  //   而收起块是**块尺寸**。共用一个槽位会让两者每次切换都互相作废（一次多 3–5ms）。
  ComPtr<ID2D1Bitmap> plateTileBmp;
  int plateTileW = 0;
  int plateTileH = 0;
  float plateTileRadius = 0.0f;
  float plateTileStrength = -1.0f;
  float plateTileBlur = -1.0f;
  float plateTileOpacity = -1.0f;   // D77f：同面板贴图（否则收起块画不出滑块效果）
  float plateTileVeil = -1.0f;
  uint32_t plateTileStamp = 0;
  uint64_t plateTileSeq = 0;
  RECT plateTileScreen{};

  // ---- 容器绘制审计（供探针判"容器是否单一且连续"，见 Renderer.h 的访问器）----
  //   记录的是**真正画下去的那个圆角矩形**（viewport 坐标 + 半径），不是另算一份 ——
  //   照 KI-102 教训：钩子若读缓存/另算，就会出现"产品坏了而钩子仍报 OK"的假绿。
  int auditDraws = 0;
  // ---- D59：上一次 RenderPass **实际采用**的浮点视口（接线层证据，见 Renderer.h 访问器）----
  //   每帧开头先清空，只有真读到 `in.viewportF` 时才写入 ⇒ "忘接线"会如实表现为"空"。
  FloatRect lastViewportF{};
  // D46：容器几何的**完整读回**（第一次画下的那份；见 Renderer.h 的 MorphContainerAudit）
  bool auditRectValid = false;
  float auditRect[6] = {0, 0, 0, 0, 0, 0};
  // KI-266：本帧画出的"空位"个数（见 emptySlotDrawsForTest 的口径说明）
  int emptySlotDraws = 0;

  // ---- 2026-10-31：本帧第 0 个条目的**图标框 / 名称框**（窗口坐标 px）----
  //   slot 0 = 形变单趟（nameBoxAt/itemBoxAt 那趟）· slot 1 = 静止/常规面板趟。
  //   为什么要记"真正用的矩形"：D48 原来靠"全帧白色像素质心"，玻璃镜面环也是近白像素，
  //   实测同一份几何能读出 2.5px 的假差。几何等式不依赖抗锯齿，也不依赖高光位置。
  struct LastItemBox {
    bool ok = false;
    float ix = 0.0f, iy = 0.0f, isz = 0.0f;    // 图标框（左上 + 边长）
    float nx = 0.0f, ny = 0.0f, nw = 0.0f, nh = 0.0f;   // 名称框（左上 + 宽高）
  };
  LastItemBox lastItem[2];

  // ---- D34 形变尺度审计（见 Renderer.h 的 MorphScaleAudit）----
  bool msValid = false;
  float msFrameScale = 0.0f;
  float msContentScale = 0.0f;
  float msFrameAspect = 0.0f;

  bool EnsureFormat(ComPtr<IDWriteTextFormat>* slot, const wchar_t* family, float sizePx,
                    DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT parAlign) const {
    if (slot->Get()) return true;
    ComPtr<IDWriteTextFormat> f;
    HRESULT hr = dwrite->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                         sizePx, L"zh-CN", f.GetAddressOf());
    if (FAILED(hr)) return false;
    f->SetTextAlignment(align);
    f->SetParagraphAlignment(parAlign);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    *slot = f;
    return true;
  }

  // ---- B7b-3b/3c：气泡文本格式（单行 + 不换行 + 靠左 + 纵向居中）----
  //   为什么不走 EnsureFormat：那个函数固定 WRAP（面板用得多行），而气泡**必须**单行 ——
  //   多行气泡会把名字折成两行、宽度算不准，PlaceFor 的居中也会歪。
  //   为什么按 scale 记 key 而不是复用 `cachedFormatScale`：气泡可能在 Render() 之前就被用到
  //   （启动失败提示），那时 cachedFormatScale 还是 -1，跟着它走会永远重建。
  bool EnsureBubbleFormat(float scale) {
    const int key = (int)std::lround(scale * 100.0f);
    if (bubbleFormat.Get() && bubbleFormatScale == key) return true;
    bubbleFormat.Reset();
    ComPtr<IDWriteTextFormat> f;
    const HRESULT hr = dwrite->CreateTextFormat(
        L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, kBubbleFontDip * scale, L"zh-CN", f.GetAddressOf());
    if (FAILED(hr)) return false;
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    bubbleFormat = f;
    bubbleFormatScale = key;
    // 气泡 layout 也进 textLayoutCache（kind=2）⇒ 格式换了必须同批清掉（同 nameFormat 的理由）。
    textLayoutCache.clear();
    return true;
  }
};

Renderer::~Renderer() { Shutdown(); }

bool Renderer::Init() {
  if (ready()) return true;
  if (!impl_) impl_ = new Impl();

  D2D1_FACTORY_OPTIONS opts{};
  HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                 reinterpret_cast<void**>(impl_->d2d.GetAddressOf()));
  if (FAILED(hr)) {
    Log::Error(L"Renderer: D2D1CreateFactory 失败 " + HrText(hr));
    return false;
  }
  hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                           reinterpret_cast<IUnknown**>(impl_->dwrite.GetAddressOf()));
  if (FAILED(hr)) {
    Log::Error(L"Renderer: DWriteCreateFactory 失败 " + HrText(hr));
    return false;
  }
  hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(impl_->wic.GetAddressOf()));
  if (FAILED(hr)) {
    Log::Error(L"Renderer: WIC 工厂创建失败 " + HrText(hr));
    return false;
  }
  d2d_ = impl_->d2d.Get();
  dwrite_ = impl_->dwrite.Get();
  Log::Info(L"Renderer: D2D/DWrite/WIC 就绪");
  return true;
}

// ---- 容器绘制审计（供探针判"容器是否在场"）----
//   ⚠ 必须在**真正绘制容器的那一行**调用（传的就是画下去的那个几何），不得另算一份 ——
//     照 KI-102 教训：钩子读缓存或自己重算 ⇒ 产品坏了而断言仍报 OK（假绿）。
void Renderer::AuditContainer(float l, float t, float r, float b, float rx, float ry) {
  if (!impl_) return;
  // D46：把**第一次**画下的几何完整存一份供探针读回（"内容 ⊆ 容器"断言用它）。
  if (impl_->auditDraws == 0) {
    impl_->auditRect[0] = l; impl_->auditRect[1] = t;
    impl_->auditRect[2] = r; impl_->auditRect[3] = b;
    impl_->auditRect[4] = rx; impl_->auditRect[5] = ry;
    impl_->auditRectValid = true;
  }
  // ---- KI-177（D56）：`auditGeom`/`auditEqual`（"两趟容器几何是否重合"）**已删除** ——
  //   两趟复合路径删除后一帧结构性只画一个容器，该量恒为真（永远绿的断言，KI-092 同族）。
  ++impl_->auditDraws;
}

// ---- D36（2026-10-16 用户：「优化缩放过程中出现的不等距问题」）----
//   **内容块高**：一个格子内"图标 + 间隙 + 名称行"占的纵向高度（px）。
//   为什么必须单独抽出来、且**只能有一处实现**：
//     展开态的"格内纵向偏移"与"面板边距 M"都必须由**这一个量**推出。此前两处各推一遍 ——
//       · M 由 `⌈(S − 图标)/2⌉` 推（只考虑图标）；
//       · iconOffY 却沿用**收起态**口径（块贴格顶、下方留名称）。
//     两者依据不同的量 ⇒ 必然打架（KI-102 同族教训：不许在第二处重新推导同一几何）。
//   实测（120dpi，S=85，图标 60）：内容块高 = 60 + 5 + 18 = 83px，几乎占满 85px 格高
//     ⇒ 格内居中偏移 = ⌊(85 − 83)/2⌋ = 1px（内容几乎顶格）。
//   为什么"8 DIP 内边距下限"没把它撑开：下限是约束**面板边距 M** 的，不是约束格内偏移的；
//     M 在 D36 后由 `max(kPadMinDip, ⌈(S − 内容块高)/2⌉)` 推 ⇒ 本机 = max(10, 1) = 10px，
//     而格内偏移 = 1px ⇒ 上留白 = 10 + 1 = 11、下留白 = 10 + 1 = 11（相等）。
//   ⚠ 两处必须**同一个算式**：M 在 LayoutEngine（DIP 常量 → px），格内偏移在这里（scale）。
//     为此 LayoutEngine 加了 kContentNameGapDip / kContentNameLineDip 两个常量与这里同值；
//     改一处必须改两处，已在两侧注释互相点名（KI-102 同族教训）。
float Renderer::ContentBlockHeightPx(float scale) {
  // ⚠⚠ 不在这里重推算式，而是**换算成 px 后调 LayoutEngine 的唯一实现**
  //   —— 我最初在这里写 float 算式，实测与引擎在 120dpi 下差 0.5px（82.5 vs 83），
  //      对抗性输入下会让 M 差 1px（见 LayoutEngine.h 的 D36 注释）。
  //   scale → dpi 反推：dpi = scale × 96（scale 就是 dpi/96，探针与产品都这么算）。
  const UINT dpi = (UINT)(scale * 96.0f + 0.5f);
  const int graphicPx = (int)((float)kIconDip * scale + 0.5f);   // = 桌面图形边长 px
  return (float)LayoutEngine::ContentBlockHeightPx(graphicPx, dpi);
}

// 展开态"内容在格内的纵向偏移"（px）：把内容块在**格内**垂直居中。
//   ⚠ 为什么不是"贴顶 + 6 DIP"：那是**收起态**口径（块贴格顶、下方留给名称与桌面标签行），
//     展开态沿用它会让内容整体偏上 —— 实测终态帧上下留白 25 vs 21（mock 复算 +14px 偏差）。
//   返回 = (格高 − 内容块高) / 2；格高不足时返回 0（内容顶到格顶，不产生负偏移）。
float Renderer::ExpandedIconOffsetY(float cellH, float scale) {
  const float off = (cellH - ContentBlockHeightPx(scale)) * 0.5f;
  return (off > 0.0f) ? off : 0.0f;
}

// 展开态"内容包络到面板边的上/下留白"（px）——**判据用的量**，与绘制同源。
//   为什么单独给出来：探针要断言"四边留白相等"，而它必须与绘制**用同一个算式**，
//   否则就是"夹具自己算一遍、再与自己的算式比"（KI-102 同族：同义反复的假绿）。
//   上留白 = M + 格内偏移；下留白 = M + (格高 − 格内偏移 − 内容块高)。
float Renderer::ExpandedInsetTopPx(int marginPx, float cellH, float scale) {
  return (float)marginPx + ExpandedIconOffsetY(cellH, scale);
}
float Renderer::ExpandedInsetBottomPx(int marginPx, float cellH, float scale) {
  const float off = ExpandedIconOffsetY(cellH, scale);
  const float below = cellH - off - ContentBlockHeightPx(scale);
  return (float)marginPx + ((below > 0.0f) ? below : 0.0f);
}

// ---- D32 方形口径：条目名最多能放几行（1 = 单行末尾省略号）----
//   判据是**真实格高**：图标顶偏移（kCollapsedTopPadDip）+ 图标高 + 图标到名称的间隙（4 DIP）
//   之后剩下的高度里，能装下几个 `kNameLineDip` 行。
//   实测依据（为什么必须有这条）：
//     · 非方形口径格高 128px：剩余 ≈ 48px，两行（35px）放得下 ⇒ 返回 2，行为与改动前一致。
//     · 方形口径格高 95px：剩余 ≈ 15px，两行放不下 ⇒ 返回 1（实测两行名字会溢出 ~230 像素/格）。
//   ⚠ 上限恒为 2（D5 契约"最多 2 行"不放开）；下限 1（至少给一行，哪怕挤）。
//   ⚠ D33（2026-10-16）：格边长成为**自由排版量**（kTileStepDip，本机 85px）⇒ 垂直预算进一步收紧：
//     S=95 时剩余 22.5px（一行 17.5px 刚好）、S=85 时只剩 12.5px（**一行也放不下**）。
//     因此除"行数"外还必须给**字号/行高**留出收缩余地，否则名称会越出格底压到下一行
//     （实测 S=85 时溢出 328 个文字像素）。
int Renderer::NameLineCapacity(int cellH, int iconPx, float scale) {
  const float top = (float)LayoutEngine::kCollapsedTopPadDip * scale;   // 图标在格内的上留白
  const float gap = 4.0f * scale;                                      // 图标底 → 名称顶
  const float avail = (float)cellH - top - (float)iconPx - gap;
  const float line = (float)kNameLineDip * scale;
  if (line <= 0.0f) return 2;
  int n = (int)(avail / line);
  if (n > 2) n = 2;   // D5 上限
  if (n < 1) n = 1;   // 至少一行
  return n;
}

// ---- D33：名称的**实际可用高度**（px）与随之收缩的字号 ----
//   为什么需要：格高不够时不能只"限行数"——行数下限是 1，而一行的 17.5px 在 S=85 下也放不下。
//   本函数给出真实可用高度；调用方据此把"行高/字号"按比例压下来（保持可读、不越界）。
//   返回可用高度（px）；调用方按 min(1, avail/(行高×行数)) 缩放字号。
float Renderer::NameAvailHeightPx(int cellH, int iconPx, float scale) {
  const float top = (float)LayoutEngine::kCollapsedTopPadDip * scale;
  const float gap = 4.0f * scale;
  const float avail = (float)cellH - top - (float)iconPx - gap;
  return (avail > 0.0f) ? avail : 0.0f;
}

int Renderer::morphContainerDrawsForTest() const { return impl_ ? impl_->auditDraws : -1; }
int Renderer::emptySlotDrawsForTest() const { return impl_ ? impl_->emptySlotDraws : -1; }

// D59：上一次 RenderPass 实际采用的浮点视口（空 = 该帧没走亚像素路径）
FloatRect Renderer::viewportFForTest() const { return impl_ ? impl_->lastViewportF : FloatRect{}; }

void Renderer::AuditMorphScale(float frameScale, float contentScale, float frameAspect) {
  if (!impl_) return;
  impl_->msValid = true;
  impl_->msFrameScale = frameScale;
  impl_->msContentScale = contentScale;
  impl_->msFrameAspect = frameAspect;
}
Renderer::MorphScaleAudit Renderer::morphScaleAuditForTest() const {
  MorphScaleAudit a;
  if (!impl_) return a;
  a.valid = impl_->msValid;
  a.frameScale = impl_->msFrameScale;
  a.contentScale = impl_->msContentScale;
  a.frameAspect = impl_->msFrameAspect;
  return a;
}
void Renderer::resetMorphScaleAuditForTest() {
  if (!impl_) return;
  impl_->msValid = false;
  impl_->msFrameScale = 0.0f;
  impl_->msContentScale = 0.0f;
  impl_->msFrameAspect = 0.0f;
}
void Renderer::ResetFrameAudit() {
  if (!impl_) return;
  impl_->auditDraws = 0;
  impl_->auditRectValid = false;
  for (int i = 0; i < 6; ++i) { impl_->auditRect[i] = 0.0f; }
  for (int s = 0; s < 2; ++s) impl_->lastItem[s] = Renderer::Impl::LastItemBox{};
}

// 2026-10-31：本帧第 slot 趟画出的**第 0 个条目的图标框与名称框**（窗口坐标 px）。
//   为什么要有它：D48 原来用"全帧白色像素质心"判"文字相对图标有没有动"，
//   而玻璃的镜面环高光也是近白像素 ⇒ 量到的是"白色像素整体重心"，同一份几何也能读出
//   2.5px 的假差（实测两次改动的 dx 都落在 2.50~2.51）。改成回填绘制时**真正用的矩形**，
//   判据就从"像素统计"变成"几何等式"，不再受抗锯齿/高光干扰。
bool Renderer::lastItemBoxForTest(int slot, float* ix, float* iy, float* isz,
                                  float* nx, float* ny, float* nw, float* nh) const {
  if (!impl_ || slot < 0 || slot > 1) return false;
  const Impl::LastItemBox& b = impl_->lastItem[slot];
  if (!b.ok) return false;
  if (ix) *ix = b.ix;
  if (iy) *iy = b.iy;
  if (isz) *isz = b.isz;
  if (nx) *nx = b.nx;
  if (ny) *ny = b.ny;
  if (nw) *nw = b.nw;
  if (nh) *nh = b.nh;
  return true;
}

// D46：容器几何读回（见 Renderer.h 的 MorphContainerAudit 说明）
Renderer::MorphContainerAudit Renderer::morphContainerAuditForTest() const {
  MorphContainerAudit a{};
  if (!impl_) return a;
  a.valid = impl_->auditRectValid;
  a.l = impl_->auditRect[0]; a.t = impl_->auditRect[1];
  a.r = impl_->auditRect[2]; a.b = impl_->auditRect[3];
  a.rx = impl_->auditRect[4]; a.ry = impl_->auditRect[5];
  return a;
}

// ---- B7c 热点②（2026-10-20）：条目名/块下标签的 `IDWriteTextLayout` 复用 ----
// 为什么（实测口径）：形变期每帧对 9 个条目各建一次 layout + 一次 trimming sign，
//   而这两者的**构造参数在整段动画里是常量**（宽高/行距只依赖 layout 与 DPI）。
//   ⇒ 40+ 帧 × 9 条目 × 2 个 COM 对象 = 每段动画上千次分配，全部可省。
// 语义等价性：layout 是**不可变的排版结果**，绘制位置由 `DrawTextLayout(pt, ...)` 传入 ⇒
//   复用同一个 layout 画在不同位置，与每帧新建一个**逐像素相同**（见门禁与端点比对）。
// 失效：只允许在"格式档变化"处整体 clear（见 RenderPass 里 cachedFormatScale 分支）——
//   那正是四个 IDWriteTextFormat 被 Reset 的地方；layout 持有它们，漏清就会停在旧字号。
//
// kind：0 = 条目名（nameFormat，带行距覆盖）· 1 = 块下标签（labelFormat，无行距覆盖）
//       2 = 气泡（bubbleFormat，单行 NO_WRAP；见 B7b-3b/3c）
// spacingPx：行距（≤0 表示不覆盖）；w/h：布局可用宽高（像素）
IDWriteTextLayout* Renderer::CachedNameLayout(const std::wstring& text, int kind,
                                             float w, float h, float spacingPx) {
  if (!impl_ || !impl_->dwrite || text.empty()) return nullptr;
  Impl::TextLayoutKey key;
  key.text = text;
  key.kind = kind;
  // ⚠ 取整而不是按 float 做键：浮点抖动（nameW 在形变期由 layout 决定、理论恒定）
  //   会产生大量几乎相同的键 ⇒ 缓存永不命中，等于没做。1px 内的差异不改变排版。
  key.w = (int)std::lround(w);
  key.h = (int)std::lround(h);
  key.spacing = (int)std::lround(spacingPx);

  auto found = impl_->textLayoutCache.find(key);
  if (found != impl_->textLayoutCache.end()) return found->second.Get();

  IDWriteTextFormat* fmt = (kind == 1) ? impl_->labelFormat.Get()
                                        : (kind == 2 ? impl_->bubbleFormat.Get()
                                                     : impl_->nameFormat.Get());
  if (!fmt) return nullptr;
  ComPtr<IDWriteTextLayout> lay;
  if (FAILED(impl_->dwrite->CreateTextLayout(text.c_str(), (UINT32)text.size(), fmt, w, h,
                                             lay.GetAddressOf()))) {
    return nullptr;   // 失败**不缓存**：下帧可能已具备条件（与 getIcon 的失败处理一致）
  }
  if (spacingPx > 0.0f) {
    // ⚠ D48：这一句原先**只在静止路径有**，是文字纵向跳 5px 的直接原因。
    //   形变路径与静止路径必须用**同一组**行距参数 —— 现由本函数单一实现，天然不会分叉。
    lay->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacingPx, spacingPx * 0.8f);
  }
  ComPtr<IDWriteInlineObject> ell;
  if (SUCCEEDED(impl_->dwrite->CreateEllipsisTrimmingSign(fmt, ell.GetAddressOf()))) {
    DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    lay->SetTrimming(&tr, ell.Get());
  }
  // 上限防御：文本缓存的键含文本内容，极端情况下（大量不同条目名 × 多档 DPI）会积累。
  //   512 远超实际（9 条目 × 若干档），超过就整批丢弃 —— 宁可少命中，不许无界增长。
  if (impl_->textLayoutCache.size() > 512) impl_->textLayoutCache.clear();
  IDWriteTextLayout* raw = lay.Get();
  // 先交出一份引用给缓存（ComPtr 拷贝 +1），缓存持有；返回裸指针仅供本帧绘制借用。
  impl_->textLayoutCache.emplace(key, lay);
  return raw;
}

void Renderer::Shutdown() {
  if (impl_) {
    impl_->iconCache.clear();
    impl_->iconFailRetryAt.clear();
    impl_->textLayoutCache.clear();
    impl_->rt.Reset();
    impl_->target.Reset();
    impl_->cachedW = impl_->cachedH = 0;
    impl_->nameFormat.Reset();
    impl_->emptyFormat.Reset();
    impl_->badgeFormat.Reset();
    // B7b-3b/3c：气泡槽位（格式 + 位图 + 目标）一并释放 —— 漏掉它们会在
    //   "设置里切 DPI/重置渲染器"的路径上留下一个指向已销毁工厂的格式对象。
    impl_->bubbleRt.Reset();
    impl_->bubbleTarget.Reset();
    impl_->bubbleFormat.Reset();
    impl_->bubbleW = impl_->bubbleH = 0;
    impl_->bubbleFormatScale = -1;
    impl_->wic.Reset();
    impl_->dwrite.Reset();
    impl_->d2d.Reset();
    delete impl_;
    impl_ = nullptr;
  }
  d2d_ = nullptr;
  dwrite_ = nullptr;
}

// ============================================================================
// B7b-3b/3c（2026-10-28）：自绘气泡 —— 量测 / 出图 / 截断判定
// ============================================================================
// 为什么这三件事放在渲染器里（而不是气泡窗口类里）：
//   · "名字会不会被截断"必须用**面板同一个字体档与同一套几何**（nameW/行数/字号收缩）来判，
//     而那套常量（kNameFontDip、NameLineCapacity、NameAvailHeightPx）都在渲染器里；
//   · 气泡出图要复用 D2D/DWrite/WIC 工厂与 `textLayoutCache` —— 独立再建一套等于把
//     工作集预算（A4：40MB）再切一刀。
//   ⚠ 三者都**不碰窗口**：`--test-render` 可以在没有 HWND 的情况下逐像素断言气泡。
BubbleMetrics Renderer::MeasureBubble(const BubbleInput& in) {
  BubbleMetrics out;
  if (!impl_ || !impl_->dwrite || in.text.empty()) return out;
  const float scale = (float)(in.dpi ? in.dpi : 96) / 96.0f;
  if (!impl_->EnsureBubbleFormat(scale)) return out;

  // 自然宽 = "完全不截断时需要多宽"：给一个足够大的布局宽（8192）且**不设 trimming**
  //   ⇒ 量到的是文本自身宽度。（若这里就设 maxWidth，量出来永远 == maxWidth，
  //     truncated 判据会恒为假 —— 那是"夹具自己证明自己"的典型错法。）
  ComPtr<IDWriteTextLayout> lay;
  const HRESULT hr = impl_->dwrite->CreateTextLayout(in.text.c_str(), (UINT32)in.text.size(),
                                                     impl_->bubbleFormat.Get(), 8192.0f, 4096.0f,
                                                     lay.GetAddressOf());
  if (FAILED(hr)) return out;
  DWRITE_TEXT_METRICS m{};
  if (FAILED(lay->GetMetrics(&m))) return out;
  const float naturalW =
      (m.widthIncludingTrailingWhitespace > 0.0f) ? m.widthIncludingTrailingWhitespace : m.width;
  const float maxW = (in.maxTextWidthPx > 0) ? (float)in.maxTextWidthPx : naturalW;
  // 0.5px 容差：DirectWrite 的宽度是浮点，等于 maxW 时不该判成"截断"（否则每个名字都弹气泡）
  out.truncated = naturalW > maxW + 0.5f;
  const float textW = out.truncated ? maxW : naturalW;

  const float padX = kBubblePadXDip * scale;
  const float padY = kBubblePadYDip * scale;
  out.textW = (int)std::ceil(textW);
  out.w = (int)std::ceil(textW + padX * 2.0f);
  // 高按**常量行高**算，不取 `m.height`：气泡是单行 NO_WRAP，行高由令牌定死；
  //   取 m.height 会让不同字符（有无降部/中文）给出不同气泡高度 ⇒ 连续的几条提示会"跳高矮"。
  out.h = (int)std::ceil(kBubbleLineDip * scale + padY * 2.0f);
  out.ok = (out.w > 0 && out.h > 0 && out.textW > 0);
  if (!out.ok) Log::Warn(L"Renderer: 气泡量测得到空尺寸 text=" + in.text);
  return out;
}

bool Renderer::RenderBubble(const BubbleInput& in, RenderSurface* out, BubbleMetrics* metrics) {
  if (!out || !impl_ || !impl_->d2d || !impl_->dwrite) return false;
  const BubbleMetrics me = MeasureBubble(in);
  if (metrics) *metrics = me;
  if (!me.ok) return false;
  const int w = me.w;
  const int h = me.h;
  const float scale = (float)(in.dpi ? in.dpi : 96) / 96.0f;

  // 目标按尺寸复用（气泡尺寸只在文本/DPI 变化时变）
  if (!impl_->bubbleTarget || !impl_->bubbleRt || impl_->bubbleW != w || impl_->bubbleH != h) {
    impl_->bubbleRt.Reset();
    impl_->bubbleTarget.Reset();
    impl_->bubbleW = impl_->bubbleH = 0;
    HRESULT hr = impl_->wic->CreateBitmap((UINT)w, (UINT)h, GUID_WICPixelFormat32bppPBGRA,
                                          WICBitmapCacheOnLoad, impl_->bubbleTarget.GetAddressOf());
    if (FAILED(hr)) {
      Log::Error(L"Renderer: 气泡 WIC CreateBitmap 失败 " + HrText(hr));
      return false;
    }
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    hr = impl_->d2d->CreateWicBitmapRenderTarget(impl_->bubbleTarget.Get(), props,
                                                impl_->bubbleRt.GetAddressOf());
    if (FAILED(hr)) {
      Log::Error(L"Renderer: 气泡 CreateWicBitmapRenderTarget 失败 " + HrText(hr));
      impl_->bubbleTarget.Reset();
      return false;
    }
    impl_->bubbleW = w;
    impl_->bubbleH = h;
  }
  ID2D1RenderTarget* rt = impl_->bubbleRt.Get();
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(Rgba(255, 255, 255, 1.0f), brush.GetAddressOf()))) {
    Log::Error(L"Renderer: 气泡 CreateSolidColorBrush 失败");
    return false;
  }
  rt->BeginDraw();
  rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  rt->Clear(RgbaF(0.0f, 0.0f, 0.0f, 0.0f));

  const float r = kBubbleRadiusDip * scale;
  // 0.5px 内缩：描边**压在像素上**而不是压在边界上，否则圆角外的抗锯齿会被 ULW 的
  //   预乘 alpha 放大成"一圈灰边"（和面板 1px 玻璃线同一个坑）。
  const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f),
                                                 r, r);
  // 底：深色档近黑（.92）/ 浅色档近白（.95）。不透明度取高值不是"偷懒"：
  //   气泡上永远压着**任意**壁纸/窗口，可读性优先于"透"（玻璃那套是容器，气泡是注释）。
  brush->SetColor(in.dark ? Rgba(28, 29, 34, 0.92f) : Rgba(250, 250, 252, 0.95f));
  rt->FillRoundedRectangle(rr, brush.Get());
  brush->SetColor(in.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.10f));
  rt->DrawRoundedRectangle(rr, brush.Get(), 1.0f);

  // 文本：走 CachedNameLayout（kind=2）⇒ 与面板共用 trimming（省略号）实现
  const float padX = kBubblePadXDip * scale;
  const float padY = kBubblePadYDip * scale;
  IDWriteTextLayout* lay =
      CachedNameLayout(in.text, 2, (float)me.textW, kBubbleLineDip * scale, 0.0f);
  if (!lay) {
    Log::Warn(L"Renderer: 气泡文本布局失败 text=" + in.text);
  } else {
    brush->SetColor(in.dark ? RgbaF(1.0f, 1.0f, 1.0f, 0.96f) : RgbaF(0.06f, 0.07f, 0.09f, 0.92f));
    rt->DrawTextLayout(D2D1::Point2F(padX, padY), lay, brush.Get());
  }
  const HRESULT hrEnd = rt->EndDraw();
  if (FAILED(hrEnd)) {
    Log::Error(L"Renderer: 气泡 EndDraw 失败 " + HrText(hrEnd));
    return false;
  }

  // 回读成 CPU 缓冲（与面板同一条 ULW 路线：预乘 BGRA、top-down、stride = w*4）
  out->w = w;
  out->h = h;
  out->bgra.assign((size_t)w * (size_t)h * 4, 0);
  WICRect lockRect{0, 0, w, h};
  ComPtr<IWICBitmapLock> lock;
  if (FAILED(impl_->bubbleTarget->Lock(&lockRect, WICBitmapLockRead, lock.GetAddressOf()))) {
    Log::Error(L"Renderer: 气泡 IWICBitmap::Lock 失败");
    return false;
  }
  UINT cb = 0;
  BYTE* src = nullptr;
  UINT stride = 0;
  lock->GetStride(&stride);
  if (FAILED(lock->GetDataPointer(&cb, &src)) || !src) {
    Log::Error(L"Renderer: 气泡 GetDataPointer 失败");
    return false;
  }
  for (int y = 0; y < h; ++y) {
    memcpy(out->bgra.data() + (size_t)y * (size_t)w * 4, src + (size_t)y * stride, (size_t)w * 4);
  }
  return true;
}

bool Renderer::NameTruncatedInCell(const std::wstring& name, int cellWpx, int cellHpx, UINT dpi) {
  if (!impl_ || !impl_->dwrite || name.empty() || cellWpx <= 0 || cellHpx <= 0) return false;
  const float scale = (float)(dpi ? dpi : 96) / 96.0f;
  // 临时格式（不复用 nameFormat）：本函数只在"悬停变化"时调一次，不在每帧路径上；
  //   复用会与 Render() 的格式档失效耦合（DPI 变了却量到旧字号 ⇒ 判据悄悄失效）。
  ComPtr<IDWriteTextFormat> fmt;
  const HRESULT hrF = impl_->dwrite->CreateTextFormat(
      L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
      DWRITE_FONT_STRETCH_NORMAL, kNameFontDip * scale, L"zh-CN", fmt.GetAddressOf());
  if (FAILED(hrF)) return false;
  fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
  fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

  // 以下四行与条目绘制**逐值同源**（cells 是正方形 ⇒ 行高参数用格宽，与 1757/2072 行一致）
  const float iconPx = (float)kIconDip * scale;
  const int nameLines = NameLineCapacity(cellWpx, (int)iconPx, scale);
  const float avail = NameAvailHeightPx(cellWpx, (int)iconPx, scale);
  const float need = kNameLineDip * (float)nameLines * scale;
  float shrink = (avail > 0.0f && need > 0.0f) ? (avail / need) : 1.0f;
  if (shrink > 1.0f) shrink = 1.0f;
  if (shrink < 0.55f) shrink = 0.55f;
  const float nameW = (float)cellWpx - 8.0f * scale;
  const float nameH = kNameLineDip * (float)nameLines * scale * shrink;
  const float spacing = kNameLineDip * scale * shrink;

  ComPtr<IDWriteTextLayout> lay;
  // 高给足（4096）：量"要多少高才画得完"，不设 trimming —— 与 MeasureBubble 同一套判据口径。
  const HRESULT hr = impl_->dwrite->CreateTextLayout(name.c_str(), (UINT32)name.size(), fmt.Get(),
                                                     nameW, 4096.0f, lay.GetAddressOf());
  if (FAILED(hr)) return false;
  lay->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacing, spacing * 0.8f);
  DWRITE_TEXT_METRICS m{};
  if (FAILED(lay->GetMetrics(&m))) return false;
  // 需要的高度 > 可用高 ⇒ 面板里必然出现省略号（或压到格底）
  return m.height > nameH + 0.5f;
}

// ============================================================================
// 2026-10-15 · 窗口生长 + macOS Launchpad 式内容交叉淡变
// ============================================================================
// 为什么需要它（背景，勿删）：
//   用户诉求是"窗口由小变大"，且**固定块的一个角向对角方向扩大**。
//   但块是 ~95×95 正方形、面板是 ~405×550 长方形，宽高比不同 ⇒
//   ① 若把块"拉伸"到面板矩形，块内 3×3 微预览必被拉扁（用户可见的变形）；
//   ② 若把块"等比放大"，它追不上飞快变大的窗口 ⇒ 周围出现大片空白。
//   我此前在这两条路上反复了 7 轮，都是同一个数学矛盾。
//
//   真实系统（macOS Launchpad / Android Launcher3 / iOS Springboard）**不做块形变**：
//   它们的做法是「**容器连续形变 + 内容交叉溶解**」——
//     · 容器（圆角玻璃）按进度连续铺满窗口，始终不透明、无空白；
//     · 块的微预览在前段淡出，面板条目在后段淡入，靠**时间同步**而非几何连续
//       形成"文件夹张开了"的观感。
//   本实现即照此：两趟分别用"块矩形 → 窗口"与"面板矩形 → 窗口"的变换作图，
//   再按归一的权重线性合成 ⇒ 容器不透明度全程连续，内容平滑溶解。
//
// 权重曲线为什么这样取（纯静态函数，供探针逐点断言）：
//   主体是**单层缩放**（面板随窗口缩放），块只作开场。
//   ⚠ 2026-10-15 实测记录（帧率排查）：曾把重叠区（两趟复合 = 单帧成本翻倍）
//     从 [0.15,0.30] 收窄到 [0.18,0.34] 想省帧 —— **实测帧数 11 → 11（无收益）**，
//     说明瓶颈不在"少数重型帧"，而在**每一帧的固定开销**（见 tools/recheck/measure-fps.ps1 与
//     known-issues 的帧率条目）。该改动已还原，不保留无实测收益的"优化"。
float Renderer::BlockAlphaFor(double p) {
  const double a = (p <= 0.15) ? 1.0 : ((p >= 0.30) ? 0.0 : (0.30 - p) / 0.15);
  return (float)a;
}

float Renderer::PanelAlphaFor(double p) {
  const double a = (p <= 0.15) ? 0.0 : ((p >= 0.30) ? 1.0 : (p - 0.15) / 0.15);
  return (float)a;
}

// ---- D41：名称透明度（**与几何同一个进度 t**，不再另起一条时间轴）----
//   取值：t ≤ 0.55 → 0（图标还在飞行，名称不抢注意力）；0.55→0.80 平滑淡入；≥0.80 → 1。
//   为什么是"平滑窗"而不是"硬阈值"：
//     硬阈值（如 `t > 0.6 ? 1 : 0`）会让名称**整块突然出现/消失** ⇒ 内容包络的下缘**跳变**
//     ⇒ 就是用户看到的"间距不等"。平滑窗让包络的变化连续，配合静止的格位即可避免跳变。
//   ⚠ 为什么起点是 0.55 而不是更早：名称在起点态**不存在**，过早出现会与"图标飞向格位"抢注意力。
float Renderer::NameAlphaFor(double t) {
  if (t <= 0.55) return 0.0f;
  if (t >= 0.80) return 1.0f;
  return (float)((t - 0.55) / 0.25);
}

// ---- D43：收起端**标签**透明度（与几何同一个 t）----
//   与 NameAlphaFor 管的是**不同的东西**，故不合并：
//     NameAlphaFor → 展开态的"条目名"（t 0.55→0.80 淡入）
//     LabelAlphaFor → 收起态的"块下方标签"（t 0.00→0.45 淡入，方向相反）
//   ⚠ t=0 必须返回 **1.0**：那是收起端，画面要**逐字节等于**静态收起态（A 方案的目标）。
//     若返回 0，末帧仍缺 123 个白字像素 ⇒ 硬切只剩最后一块。
float Renderer::LabelAlphaFor(double t) {
  if (t <= 0.0) return 1.0f;
  if (t >= 0.45) return 0.0f;
  return (float)((0.45 - t) / 0.45);
}

bool Renderer::Render(const RenderInput& in, RenderSurface* surface) {
  if (!surface) return false;
  ResetFrameAudit();   // 容器审计按"每帧"计（见 Renderer.h 的访问器）
  // ⚠ 必须判空：`ResetFrameAudit()` 内部有 `if (!impl_) return;`，
  //   而这里直接解引用 ⇒ 在 "Renderer 已构造但 Init 未成功/未调用" 的首帧会 AV
  //   （实测：test-widget 等创建真实窗口的支全部 0xC0000005，纯渲染的 test-render 反而不崩）。
  if (impl_) impl_->emptySlotDraws = 0;   // KI-266：空位计数按帧清零
  const bool hasVp = (in.viewportOverride.right > in.viewportOverride.left &&
                      in.viewportOverride.bottom > in.viewportOverride.top);
  const bool hasBlk = (in.morphBlockRect.right > in.morphBlockRect.left &&
                       in.morphBlockRect.bottom > in.morphBlockRect.top);
  // ---- D53：p 允许**超过 1**（弹簧的过冲），只保留 [0, 1.5] 的防御性夹取 ----
  //   ⚠ 旧写法 `expandProgress >= 1 → 1` 把过冲抹平成"终态图"：实测展开 p=1.000~1.015
  //     共 7 帧、收起最后 6/22 帧与静止终态**逐字节相同**（探针逐帧 PNG sha256）。
  //   ⚠ 上界 1.5 与 `Animator::AdvanceTo` 的进度夹取**同值**（那里也夹 1.5），两处一致；
  //     ζ=0.8 的实际峰值是 1.0152，远在界内。
  constexpr double kMaxProgress = 1.5;
  const double p = (in.expandProgress <= 0.0) ? 0.0
                   : ((in.expandProgress >= kMaxProgress) ? kMaxProgress : in.expandProgress);
  // 非形变（静止 / 终态 / 未提供窗口矩形）⇒ 走原路径，输出与改动前**逐字节一致**。
  //   ⚠ p 必须**允许为 0**：p=0 是"形变的起点"，要画的是块本身。
  //     首版误写成 `p <= 0.0` 也走原路径 ⇒ 起点落进"展开态画面板"分支，而窗口此时只有
  //     块那么大、面板矩形远在视口之外 ⇒ 定序帧 p=0 是一张**空白图**（PNG 仅 144 字节）。
  //   ⚠ D53：静态路径的判据由 `p >= 0.999` 收紧为 **`p ∈ [0.999, 1.0]`** ——
  //     p > 1 是**过冲**，必须继续走形变路径（内容按 mt 外推、容器按窗口铺满），
  //     否则过冲段又会退化成终态图（正是本轮修的缺陷）。
  //     `p ≥ 0.999 且 ≤ 1` 仍走静态路径：这是 D43/D48 端点保真契约依赖的那一段
  //     （p=0.999 处形变末帧与静止终态的残差实测 0.42px，走静态路径可让它逐值落在终态）。
  if (!hasVp || !hasBlk || (p >= 0.999 && p <= 1.0)) return RenderPass(in, surface);

  // ⚠ 2026-10-15（修"收回 bug"）：收起动画里 progress 0→1 是"大 → 小"，
  //   而两条权重曲线与"内容端点插值"都是按"小 → 大"定义的（块在前、面板在后）
  //   ⇒ 必须**反过来查**，否则内容交接方向会与窗口生长方向相反（观感很乱）。
  const double pc = in.morphReversed ? (1.0 - p) : p;

  // ---- KI-128 B：形变期"单一内容趟" ----
  // 为什么（用户实测「抽动还有压缩」的根治）：原实现是**两趟内容交叉淡变**（块趟的 3×3 微预览
  //   ↔ 面板趟的带标签条目）。两趟是**不同布局**，即使等比对齐尺寸也会"重影"。
  //   这里改成**只画一趟**：容器仍由面板几何独家提供（铺满窗口，KI-124），
  //   内容按"微预览位 → 面板格位"**逐条目插值**（同一张图标位图 ⇒ 图标真的"飞"到网格位）。
  //   ⚠ p ≤ 0.02 仍走原路径：那一帧（形变起点）必须与收起态**逐字节相同**，而它由收起趟
  //     原样绘制（含标签）—— 交给这里的插值路径会重新实现一遍端点画面，风险更大。
  if (p > 0.02) {
    RenderInput s = in;
    s.collapsed = false;
    s.expandProgress = 1.0;              // 不在 RenderPass 里再施加旧的缩放/淡变
    s.morphFillFrom = in.layout.panel;   // 容器用"面板 → 窗口"的铺满变换（KI-124）
    // ⚠ 插值进度必须**与内容交接同向** ⇒ 用 pc（收起时 = 1-p）。
    //   漏掉这一条 = 收起时图标反而在"长大" ⇒ 用户实测「收缩过程中内部会出现混乱」的根因，已修。
    s.morphT = pc;
    return RenderPass(s, surface);
  }

  const float ba = BlockAlphaFor(pc);
  const float pa = PanelAlphaFor(pc);

  // 收起趟：块**同样按当前窗口缩放**绘制（与面板趟共用同一足迹 ⇒ 重叠区不会错位）
  const double pForLabel = pc;
  auto blockPass = [&]() {
    RenderInput s = in;
    s.collapsed = true;
    s.expandProgress = 1.0;          // 不要在 RenderPass 里再施加旧的内容缩放/整幅淡变
    s.morphFillFrom = in.morphBlockRect;   // 收起态包围盒 → 当前窗口
    // ⚠ 必须把几何换成**收起态的块/标签**：展开态下 layout.icon 是锚点格（本机 120px）、
    //   labelRect 为空，直接拿去画会得到"120×120 方块、无标签"的起点（实测像素 8637 vs
    //   收起态 3957）。收起态几何由 LayoutEngine **无条件**产出（collapsedIconRect 等）。
    // ---- D46：这里**试过**把容器矩形改成 `collapsedIconRect ∪ collapsedLabelRect`，
    //   结果是**错的、已回退**（如实留痕，免得后人再试一遍）：
    //     `collapsedLabelRect` 是"标签的**可用槽位**"（D39 起被夹进 95px 方框，实测约 95 宽），
    //     不是"标签文字的实际包围盒"；与块取并集后容器涨到 ~97x87，而静止收起态的容器是
    //     **62x83** ⇒ p=0 帧的不透明像素 3977 → **7797**，D43 端点保真当场报红。
    //   ⇒ 静止收起态用的是**收起布局里的 `layout.icon`**（一个"块∪标签"的**紧**包围盒），
    //     它既不是块、也不是"块∪标签槽位"。要真正对齐三者，得让 LayoutEngine 额外产出
    //     "收起态**容器**矩形"这一项（单一真源）；那属下一步的布局改动，本轮先不动。
    s.layout.icon = in.layout.collapsedIconRect;
    s.layout.labelRect = in.layout.collapsedLabelRect;
    // ⚠ 形变**一旦开始就不再画标签**：它是"收起态"的装饰，若随窗口放大，
    //   p≈0.2 会出现一行被放大到巨大的"文件夹"字样压在面板上（实测观感杂乱）。
    //   但 **p=0 必须保留**：那一帧要与收起态**逐字节相同**（探针有硬断言），
    //   所以只在 p 明显大于 0 时才清掉。
    //   ⚠⚠ D46 修正：阈值由 `> 0.02` 改为 **`> 0.0`**。原因（实测，逐帧硬判据抓出）：
    //     在 p ∈ (0, 0.02] 这段**两趟路径**里，容器是**块**（约 63x63），而标签被画在块**下方**
    //     ⇒ 标签整个落在玻璃外面（实测 p=2%：容器 63x63、内容 51x78 ⇒ **下边越出 22px**）。
    //     那正是用户报的"内部没有待在外框里面"在动画最开头那一帧的表现。
    //   为什么这样改是安全的：`pForLabel > 0.0` 在 **p=0 仍为假** ⇒ 起点帧保留标签，
    //     D43 的"起点/终点与静止态一致"契约不受影响；而 p>0 起标签交给
    //     单趟路径的 `LabelAlphaFor(t)` 平滑淡出（两趟路径只覆盖 p ≤ 0.02）。
    if (pForLabel > 0.0) {
      s.layout.labelRect = RECT{};
      s.label.clear();
      // ⚠ KI-177（D56）：这里原本写着"容器改由面板几何提供（KI-124）"并置 `morphContainerAsPanel`。
      //   该开关只在两趟复合路径被读取，而产品恒走单趟路径 ⇒ 不可达，已随重叠复合一并删除。
      //   单趟路径的容器由上面的 `s.morphFillFrom = in.layout.panel` 独家提供（铺满窗口）。
    }
    return s;
  };
  // 面板趟：面板**按当前窗口缩放**绘制（用户口径"以原窗口为基础放大缩小"）
  auto panelPass = [&]() {
    RenderInput s = in;
    s.collapsed = false;
    s.expandProgress = 1.0;
    s.morphFillFrom = in.layout.panel;   // 面板矩形 → 当前窗口 ⇒ 内容随窗口缩放
    return s;
  };

  if (pa <= 0.001f) {                 // 前段：只有块
    return RenderPass(blockPass(), surface);
  }
  if (ba <= 0.001f) {                 // 后段：只有面板（内容随窗口缩放）
    return RenderPass(panelPass(), surface);
  }
  // ---- KI-177（D56）：「重叠区两趟复合」**已删除** ----
  //   它只在 `p > 0.02 且 morphSingleContent=false` 时才可达；而产品恒走单趟路径
  //   （上面 `p > 0.02` 的提前返回），`morphSingleContent=false` 只由探针的一个"对照帧"段落设置
  //   （该段已随本轮删除，其唯一断言只是"12 张帧落盘"）⇒ D55 复检判定为**不可达分支**。
  //   ⇒ 本函数剩余部分只服务 **p ≤ 0.02 的端点保真区**：那一帧必须与静止收起态**逐字节相同**。
  //     在该区间里 `BlockAlphaFor`/`PanelAlphaFor` 必有一侧 ≤ 0.001（两条曲线的转折点 0.15/0.30
  //     都远在 p ≤ 0.02 之外）⇒ 上面两条短路**必有一条命中**，走不到这里。
  //   ⚠ 兜底不许静默出半张图：真走到这里说明"权重曲线被改坏了"，记错误日志并退化为块趟。
  Log::Error(L"Renderer: 形变权重出现重叠区（两趟复合已删除）—— 权重曲线或分派被改坏");
  return RenderPass(blockPass(), surface);
}

// ---- 2026-11-03（KI-289）：图标解码 + 缓存（**唯一实现**）----
//   为什么从 RenderPass 的局部 lambda 提出来：动画开始前要做**预热**（见 PrewarmIcons），
//   预热走的是同一条解码/缓存/失败冷却路径。两处各写一份必然分叉（KI-102 家族）。
//   `rt` 只为 `CreateBitmapFromWicBitmap` 服务（位图不依赖它存活，见 cachedW 处的实测结论）。
ComPtr<ID2D1Bitmap> Renderer::Impl::GetIconCached(ID2D1RenderTarget* rt, float scale,
                                                   const std::wstring& path) {
  if (!rt || path.empty()) return nullptr;
  auto found = iconCache.find(path);
  if (found != iconCache.end()) return found->second;
  // 2026-10-28（P0-2）：失败过的图标在冷却期内**直接返回**（不重解码、不重复打日志）。
  //   冷却 3s：图标文件可能被临时锁住，或刚被重新生成 —— 永久拉黑会让它一直不显示。
  const uint64_t nowTick = GetTickCount64();
  {
    auto bad = iconFailRetryAt.find(path);
    if (bad != iconFailRetryAt.end() && nowTick < bad->second) return nullptr;
  }
  ComPtr<IWICBitmapDecoder> dec;
  const HRESULT h1 = wic->CreateDecoderFromFilename(
      path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.GetAddressOf());
  if (FAILED(h1)) {
    // 只在**首次失败**时打一条（冷却到期后的重试失败再打一条，用于"图标一直不出现"的排障）
    Log::Warn(L"Renderer: 图标解码失败(decoder) " + HrText(h1) + L" — " + path +
              L"（3s 内不再重试）");
    if (iconFailRetryAt.size() >= kMaxIconFailEntries) iconFailRetryAt.clear();
    iconFailRetryAt[path] = nowTick + 3000;
    return nullptr;
  }
  ComPtr<IWICBitmapFrameDecode> frame;
  const HRESULT h2 = dec->GetFrame(0, frame.GetAddressOf());
  ComPtr<IWICFormatConverter> conv;
  const HRESULT h3 = SUCCEEDED(h2) ? wic->CreateFormatConverter(conv.GetAddressOf()) : h2;
  const HRESULT h4 = SUCCEEDED(h3)
                         ? conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                            WICBitmapDitherTypeNone, nullptr, 0.0,
                                            WICBitmapPaletteTypeCustom)
                         : h3;
  // ---- A4 / KI-198（2026-10-28）：**按绘制尺寸解码**，别把整张 256² 搬进内存 ----
  //   实测背景：3 文件夹 × 30 项、图标位图约 **10.9MB**（≈124KB/项）⇒ 工作集 43.4MB 超 40MB 预算。
  //   根因：源 PNG 常是 256×256（`IconService` 请求 2× 尺寸 + 外壳 jumbo 图标），
  //   而**画面上永远是 `iconPx`（48 DIP × dpi/96，120dpi 下 = 60px）** ——
  //   256²×4 = 262KB 与 60²×4 = 14KB 相差 18 倍。
  //   为什么这样缩不改变观感：`DrawBitmap` 本来就是 1:1 贴（静止面板），形变期的映射
  //   只会把图标画得**更小**（MB.s < 1 / 微预览 = iconPx/4）⇒ 解码期缩放没有可见损失。
  //   Fant 插值比 Linear 略慢但只在解码时跑一次（每图标一次，冷启动 +几十微秒）。
  //   ⚠ 上限取 **2× 绘制尺寸**（不是 1×）：1× 时图标边缘的抗锯齿像素会明显变少，
  //     `--test-widget` 的 D48（"形变末帧文字相对图标的位置"用**饱和像素质心**量）
  //     实测从 0.5px 漂到 **1.61px** 而报红 —— 几何没变，是**测量**对被采样分辨率敏感。
  //     2× 与 `IconService` 请求的尺寸（`DipToPx(48)*2`）同一口径，也保住视网膜级的边。
  const int iconPxTarget = 2 * (int)std::lround((float)kIconDip * scale);
  ComPtr<IWICBitmapScaler> scaler;
  ComPtr<IWICBitmapSource> src;
  if (SUCCEEDED(h4) && iconPxTarget > 0 &&
      SUCCEEDED(wic->CreateBitmapScaler(scaler.GetAddressOf())) &&
      SUCCEEDED(scaler->Initialize(conv.Get(), (UINT)iconPxTarget, (UINT)iconPxTarget,
                                   WICBitmapInterpolationModeFant))) {
    src = scaler;
  } else if (SUCCEEDED(h4)) {
    src = conv;   // 缩放器不可用 ⇒ 退化为原尺寸（宁可用内存换"图标能显示"）
  }
  ComPtr<ID2D1Bitmap> b;
  const HRESULT h5 = (SUCCEEDED(h4) && src)
                         ? rt->CreateBitmapFromWicBitmap(src.Get(), nullptr, b.GetAddressOf())
                         : h4;
  if (FAILED(h5) || !b) {
    Log::Warn(L"Renderer: 图标解码失败(frame/convert/d2dbmp) GetFrame=" + HrText(h2) +
              L" conv=" + HrText(h3) + L" init=" + HrText(h4) + L" d2dbmp=" + HrText(h5) +
              L" — " + path + L"（3s 内不再重试）");
    if (iconFailRetryAt.size() >= kMaxIconFailEntries) iconFailRetryAt.clear();
    iconFailRetryAt[path] = nowTick + 3000;
    return nullptr;
  }
  // 2026-11-01（KI-282）：上限守卫（理由见 kMaxIconCacheEntries 的注释）
  if (iconCache.size() >= kMaxIconCacheEntries) iconCache.clear();
  iconCache.emplace(path, b);
  // 成功 ⇒ 清掉冷却记录（图标被重新生成的情况）
  iconFailRetryAt.erase(path);
  return b;
}

// ---- 2026-11-03（KI-289）：图标预热（见 Renderer.h 的说明）----
int Renderer::PrewarmIcons(const std::vector<std::wstring>& paths, float dpiScale) {
  if (!impl_ || !impl_->rt || paths.empty() || dpiScale <= 0.0f) return 0;
  int decoded = 0;
  for (const auto& p : paths) {
    if (p.empty()) continue;
    // 已缓存的不重复解码（这是"第二次展开几乎零成本"的原因）
    if (impl_->iconCache.find(p) != impl_->iconCache.end()) continue;
    if (impl_->GetIconCached(impl_->rt.Get(), dpiScale, p)) ++decoded;
  }
  return decoded;
}

int Renderer::iconCacheSizeForTest() const {
  return impl_ ? (int)impl_->iconCache.size() : 0;
}

bool Renderer::RenderPass(const RenderInput& in, RenderSurface* surface) {
  if (!surface) return false;
  surface->bgra.clear();
  surface->w = surface->h = 0;
  if (!in.layout.ok) {
    Log::Error(L"Renderer: layout 无效（ok=false），拒绝渲染");
    return false;
  }
  if (!Init()) return false;

  // ---- 2026-10-15：渲染原点 = 当前**窗口**矩形（窗口生长）----
  // viewportOverride 有效时用它；否则维持旧行为（origin = layout.widget 终态包围盒）。
  // 为什么必须支持覆写：窗口生长期间窗口矩形每帧在变，若仍按终态尺寸作图，
  //   位图与窗口尺寸不匹配 —— ULW 会拉伸/裁切，观感是"内容跳变"。
  RECT origin = in.layout.widget;
  const bool hasViewport = (in.viewportOverride.right > in.viewportOverride.left &&
                            in.viewportOverride.bottom > in.viewportOverride.top);
  if (hasViewport) origin = in.viewportOverride;
  const int w = origin.right - origin.left;
  const int h = origin.bottom - origin.top;
  if (w <= 0 || h <= 0) {
    Log::Error(L"Renderer: 包围盒非正 " + std::to_wstring(w) + L"x" + std::to_wstring(h));
    return false;
  }
  const float scale = (float)in.dpi / 96.0f;

  // ---- D59（2026-10-21）：**亚像素视口** —— 把"位图尺寸"与"内容几何"解耦 ----
  //   背景（known-issues §57.3）：窗口矩形只能是整数，动画后段每帧尺寸变化 <1px
  //   ⇒ `lround` 之后屏幕上是"隔 1~3 帧跳 1px"，用户描述为"末段发涩"。
  //   ⇒ 位图仍是整数窗口尺寸（ULW 的硬要求），但**内容/容器**按 `viewportF` 的精确小数
  //     缩放与平移画进去；D2D 的抗锯齿会把 0.3px 的位移如实表达成边缘 alpha 的变化。
  //   ⚠ `vl/vt` 是"视口相对位图原点"的偏移（通常 |·| ≤ 1px，可为负：取整向外时窗口略大）。
  //     整幅透明区不参与合成，故窗口比内容大一点在观感上无代价。
  float vl = 0.0f, vt = 0.0f, vw = (float)w, vh = (float)h;
  const bool hasVpF = hasViewport && in.viewportF.valid();
  impl_->lastViewportF = FloatRect{};   // 每帧先清（接线层证据：没赋值就必须表现为"空"）
  if (hasVpF) impl_->lastViewportF = in.viewportF;
  if (hasVpF) {
    vl = in.viewportF.left - (float)origin.left;
    vt = in.viewportF.top - (float)origin.top;
    vw = in.viewportF.right - in.viewportF.left;
    vh = in.viewportF.bottom - in.viewportF.top;
    if (vw <= 0.0f || vh <= 0.0f) {   // 异常兜底：退回整数视口（不猜）
      vl = vt = 0.0f;
      vw = (float)w;
      vh = (float)h;
    }
  }

  const int scaleKey = (int)std::lround(scale * 100.0f);
  if (impl_->cachedFormatScale != scaleKey) {
    impl_->nameFormat.Reset();
    impl_->emptyFormat.Reset();
    impl_->badgeFormat.Reset();
    impl_->labelFormat.Reset();
    impl_->cachedFormatScale = scaleKey;
    // ⚠ B7c 热点②：缓存的 layout **持有 TextFormat**（SetTrimming 还额外持有 trimming sign），
    //   格式被 Reset 后旧 layout 仍指向旧字号对象 ⇒ 必须同批清掉，否则 DPI 切换后字号停在旧档。
    //   把它们绑在同一处失效，是"单一失效点"原则：只允许这里 clear。
    impl_->textLayoutCache.clear();
    // A4（KI-198）：图标位图**按绘制尺寸（48 DIP × scale）解码** ⇒ DPI 换档后旧位图会被
    //   放大（糊）。只在**字号档变化**时清（DPI 变才发生），不要改到"尺寸变化"处 ——
    //   那会每帧重解码 9 张 PNG（2026-10-20 实测：单帧 1.9ms→3.5ms、抖动门禁当场报红）。
    impl_->iconCache.clear();
    impl_->iconFailRetryAt.clear();
  }
  if (!impl_->EnsureFormat(&impl_->nameFormat, L"Segoe UI Variable Text", kNameFontDip * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR) ||
      !impl_->EnsureFormat(&impl_->emptyFormat, L"Segoe UI Variable Text", kEmptyFontDip * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER) ||
      !impl_->EnsureFormat(&impl_->badgeFormat, L"Segoe UI Variable Text", 10.0f * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER) ||
      !impl_->EnsureFormat(&impl_->labelFormat, L"Segoe UI Variable Text", kLabelFontDip * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER)) {
    Log::Error(L"Renderer: CreateTextFormat 失败");
    return false;
  }

  // ---- 渲染目标：WIC 位图（预乘 alpha）----
  // ---- B7c 热点①（2026-10-20）：按**尺寸**复用 bitmap + render target ----
  //   为什么可以复用（实测前提）：同一个 `IWICBitmap` 上的 `CreateWicBitmapRenderTarget` 每帧
  //   都能 `BeginDraw/Clear/EndDraw` 重画，像素会如实反映本帧；而动画期窗口尺寸逐帧在变。
  //   ⇒ 尺寸不变时复用、尺寸变了重建。展开/收起会让尺寸连续变化，所以本条主要收益在
  //     **静止态重绘、翻页、以及尺寸停留的帧**；对"逐帧变大小"的生长阶段收益有限（如实登记）。
  //   ⚠ 失效联动（实测教训，2026-10-20 本轮踩过，别再加回来）：
  //     最初这里写了 `impl_->iconCache.clear()`（理由是"图标位图由旧 rt 创建"）。
  //     **实测是灾难性的**：动画期窗口尺寸逐帧在变 ⇒ 每帧都走本分支 ⇒ 每帧重解码 9 张 PNG
  //     ⇒ 渲染 1.9ms → **3.5ms**、最大帧耗时 10ms → 17ms ⇒ D54 抖动率门禁**当场报红**
  //     （展开 5.8% / 收起 3.2%，上界 3%）。单变量对照（stash 掉本改动）证实根因就是它。
  //     **结论：不要清。** 原实现本来就每帧新建 rt 却让 iconCache 跨 rt 存活，
  //     90 条渲染像素断言长期全绿 —— 说明 `CreateBitmapFromWicBitmap` 的产物在实际使用中
  //     不依赖创建它的 rt 存活。保持既有行为，不引入"看似正确"的连锁失效。
  if (impl_->cachedW != w || impl_->cachedH != h || !impl_->target || !impl_->rt) {
    impl_->target.Reset();
    impl_->rt.Reset();
    // ---- 2026-11-30（P3-D）：D72 重组缓存的位图**必须**随 RT 一起作废 ----
    //   `morphBmp` 由 `rt->CreateBitmap` 创建（见下方形变玻璃合成），资源域绑定**旧 rt**；
    //   RT 在这里重建后继续拿它 `DrawBitmap` 会返回 D2DERR_WRONG_RESOURCE_DOMAIN，
    //   而命中判据只看 morphW/H/radius/strength/... ⇒ `cacheHit` 持续为真、`morphGlassDrawn`
    //   也被置真 ⇒ **整段动画一路画不出玻璃**（表现：尺寸/DPI 变化后展开，玻璃是空的）。
    //   静止态零成本（这里本来就在重建路径上）。
    impl_->morphBmp.Reset();
    impl_->morphW = impl_->morphH = 0;
    HRESULT hrT = impl_->wic->CreateBitmap((UINT)w, (UINT)h, GUID_WICPixelFormat32bppPBGRA,
                                           WICBitmapCacheOnLoad, impl_->target.GetAddressOf());
    if (FAILED(hrT)) {
      Log::Error(L"Renderer: WIC CreateBitmap 失败 " + HrText(hrT));
      impl_->cachedW = impl_->cachedH = 0;
      return false;
    }
    const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    hrT = impl_->d2d->CreateWicBitmapRenderTarget(impl_->target.Get(), rtProps,
                                                  impl_->rt.GetAddressOf());
    if (FAILED(hrT)) {
      Log::Error(L"Renderer: CreateWicBitmapRenderTarget 失败 " + HrText(hrT));
      impl_->target.Reset();
      impl_->cachedW = impl_->cachedH = 0;
      return false;
    }
    impl_->cachedW = w;
    impl_->cachedH = h;
  }
  IWICBitmap* target = impl_->target.Get();
  ID2D1RenderTarget* rt = impl_->rt.Get();

  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(Rgba(255, 255, 255, 1.0f), brush.GetAddressOf()))) {
    Log::Error(L"Renderer: CreateSolidColorBrush 失败");
    return false;
  }
  // ---- B7b-4a（2026-10-28）：外投影本帧是否已经画过（收起态画在标签之前，见调用点）----
  bool shadowDrawn = false;
  // ---- B7b-1（2026-10-24）：本帧的内容调色板（浅/深主题）----
  //   取一次、全程复用：`ContentFor` 是唯一换算点，调用点只负责乘 alpha 梯度。
  //   放在这里（而不是每个分支里各取一次）是为了保证"同一帧内所有内容色同档"。
  const theme::Content pale = theme::ContentFor(in.contentDark);
  // 调色板颜色（0–1 分量）→ D2D 颜色；`a` 单独给 = 各调用点的透明度梯度（失效 0.60 / nameAlpha）
  auto paleCol = [](const theme::Rgba& c, float a) { return RgbaF(c.r, c.g, c.b, a); };

  // 名称与空态共用 1 DIP 偏移，投影跟随动效和失效条目的透明度。
  auto drawContentText = [&](IDWriteTextLayout* layout, float x, float y,
                             const theme::Rgba& ink, float opacity) {
    const float shadow = 0.85f * opacity;
#ifdef MF_WITH_PROBES
    if (!in.omitTextShadowForTest)
#endif
    {
      brush->SetColor(in.contentDark ? Rgba(0, 0, 0, shadow) : Rgba(255, 255, 255, shadow));
      rt->DrawTextLayout(D2D1::Point2F(x - scale, y - scale), layout, brush.Get());
    }
    brush->SetColor(paleCol(ink, opacity));
    rt->DrawTextLayout(D2D1::Point2F(x, y), layout, brush.Get());
  };

  // 图标解码 + 缓存（展开态与收起态**共用**）。
  // ⚠ 收起态分支原来**只查缓存、从不解码** → "先画收起态"时微预览永远是空的。
  //   首次运行靠**视觉回验**抓到（9 格全是我那条"缺图标"占位块），而像素断言当时看不见它
  //   —— 因为"首格图标 ≥2 色"被 1px 描边的抗锯齿喂饱了。
  //   逐级 hr 都留日志，避免"图标没画出来"退化成无法定位的沉默。
  // KI-289：解码/缓存逻辑抽到 GetIconCached（同一实现，探针预热路径复用它，避免两份分叉）
  auto getIcon = [&](const std::wstring& path) -> ComPtr<ID2D1Bitmap> {
    return impl_->GetIconCached(rt, scale, path);
  };
  rt->BeginDraw();
  rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  rt->Clear(RgbaF(0, 0, 0, 0));

  // ---- B4 切片 4：动画（设计-v4 §4：透明度 0→1、缩放 0.92→1）----
  // ⚠ 实现方式刻意**不用 ID2D1Layer**：KI-075 实测 PushLayer(geometricMask) 会把位图整块裁掉。
  //   这里只用两个稳的手段：`SetTransform`（缩放）+ 取回像素后按进度缩放 alpha（透明度）。
  const float prog = (float)((in.expandProgress <= 0) ? 0 : (in.expandProgress >= 1 ? 1 : in.expandProgress));
  const bool animating = prog < 0.999f;

  // ---- 2026-10-15：形变期的几何（用户口径「以原窗口为基础放大缩小」）----
  // morphFillFrom 有效 ⇒ 把该矩形**映射到整个 viewport** ⇒ 内容随窗口一起缩放。
  //   为什么这才是用户要的：曾试过"窗口作取景框、内容按真实位置绘制"（揭示模型），
  //   观感是"帘子拉开、面板本来就在那儿"，用户否决 —— 要的是**整体放大**。
  //   实测依据（mock-scaled-panel.py）：把面板缩到起点的 120×85，**看上去就是一个迷你文件夹**
  //   （小圆角方 + 3×3 小图标）⇒ 单层缩放即可自然地从"原窗口"长成面板，无需交叉淡变、无重影。
  const bool hasFill = (in.morphFillFrom.right > in.morphFillFrom.left &&
                        in.morphFillFrom.bottom > in.morphFillFrom.top);
  // ---- D43：容器几何按形变进度 t 从"面板"收敛到"收起态的块" ----
  //   （实现在下方 `containerRect` 处；这里只说明**为什么不能改 fillSrc**）
  //   ⚠⚠ 我第一版把收敛写进 `fillSrc`，结果容器仍被 fillXf **拉伸铺满**整个窗口
  //     （视觉是一团圆糊满，实测 edgeMin=0、不透明 7327 vs 目标 3969）—— 因为
  //     `fillXf` 的语义就是"把 fillSrc 逐轴铺满窗口"，改小源矩形只会被重新拉满。
  //   ⇒ `fillSrc` 保持 `in.morphFillFrom` 不变；收敛只作用于**画下去的矩形**
  //     （`containerRect`，窗口坐标）+ 该帧改用 Identity 变换画容器。
  RECT fillSrc = in.morphFillFrom;
  // ⚠ fill 参数提到**函数作用域**（原来 scoped 在 if 里）：形变期"收起趟"要复用
  //   **面板的变换**去画同一个容器，并在画完后把本趟自己的变换恢复回来（KI-124）。
  D2D1::Matrix3x2F fillXf = D2D1::Matrix3x2F::Identity();
  D2D1::Matrix3x2F contentXf = D2D1::Matrix3x2F::Identity();   // 内容用（可能与 fill 不同，见下）
  if (hasFill) {
    // D43：用**收敛后**的矩形算变换（与 drawPanelContainer 同一个源，避免分叉）
    const D2D1_RECT_F f = ToLocal(fillSrc, origin);
    const float fw = f.right - f.left;
    const float fh = f.bottom - f.top;
    // ---- D59：映射目标是 `vw×vh` 的**浮点**视口（左上角在 `vl,vt`），不再是整数位图 ----
    //   `((p − f) · s) + (vl, vt)`：D2D 行向量约定 ⇒ Translation × Scale × Translation。
    const float fx = (fw > 0.0f) ? (vw / fw) : 1.0f;
    const float fy = (fh > 0.0f) ? (vh / fh) : 1.0f;
    fillXf = D2D1::Matrix3x2F::Translation(-f.left, -f.top) * D2D1::Matrix3x2F::Scale(fx, fy) *
             D2D1::Matrix3x2F::Translation(vl, vt);
    rt->SetTransform(fillXf);
    // ---- 内容缩放模型（KI-128）----
    //   容器**永远**用 fillXf（逐轴铺满窗口 —— 这是 KI-124 的硬要求），
    //   只有**内容**可以改成等比：取小（contain，内缩）或取大（cover，裁切），并**居中**。
    //   为什么这样就顺：两趟改用同一个"取小/取大"策略后，内容在屏上的尺度会自动对齐
    //   （实测 p=25%：块趟 15px×1.59=23.9px、面板趟 60px×0.40=24.1px ⇒ 比 0.99），
    //   而现状是各按自己的源矩形逐轴放大 ⇒ 两趟既不同尺寸、又各自被拉伸（+27% vs −15%）。
    contentXf = fillXf;
    if (in.morphScale != RenderInput::MorphScale::Fill && fw > 0.0f && fh > 0.0f) {
      const float s = (in.morphScale == RenderInput::MorphScale::Contain)
                          ? (fx < fy ? fx : fy)      // contain：装得下
                          : (fx > fy ? fx : fy);     // cover  ：铺满（超出被裁）
      const float sw = fw * s, sh = fh * s;
      const float ox = (vw - sw) * 0.5f + vl - f.left * s;
      const float oy = (vh - sh) * 0.5f + vt - f.top * s;
      contentXf = D2D1::Matrix3x2F::Translation(ox, oy) * D2D1::Matrix3x2F::Scale(s, s);
    }
    // ---- D34：把**本帧真正用的两个尺度**记下来（供探针判"内外是否同步"）----
    //   frameScale   = 窗口边长 / 终态面板边长（外框相对终态的尺度）
    //   contentScale = 上面算出的等比因子（内容相对终态的尺度）
    //   "同步"的定义就是这两个数相等。记在**真正算变换的地方**、不另算一份 —— 照 KI-102 教训。
    {
      const D2D1_RECT_F pf = ToLocal(in.layout.panel, origin);
      const float pw = pf.right - pf.left;
      const float frameScale = (pw > 0.0f) ? (vw / pw) : 0.0f;
      const float frameAspect = (vh > 0.0f) ? (vw / vh) : 0.0f;
      AuditMorphScale(frameScale, contentXf._11, frameAspect);
    }
  } else if (animating && !in.collapsed && !hasViewport) {
    // 旧路径（无窗口生长时的"内容缩放"）：保留向后兼容，探针 --test-expand 仍走它。
    const D2D1_RECT_F p = ToLocal(in.layout.panel, origin);
    const float cx = (p.left + p.right) / 2.0f;
    const float cy = (p.top + p.bottom) / 2.0f;
    const float s = 0.92f + 0.08f * prog;
    D2D1::Matrix3x2F m = D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cx, cy));
    rt->SetTransform(m);
  } else {
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
  }

  // ---- 面板容器（深色罩 + 染色 + 1px 亮边）抽成 lambda，供**两趟共用**（KI-124）----
  //   为什么必须共用：形变期"收起趟"若什么都不画，则面板趟权重为 0 的那一段整帧没有容器
  //   （实测 edgeMin=0、不透明像素 4431→1611）；若画**自己的**收起态容器，则重叠区又出现
  //   两条不同半径的轮廓（KI-116）。唯一同时满足"无空白 + 唯一"的做法是：
  //   **两趟画同一个圆角矩形（同局部几何 + 同变换）** ⇒ 归一权重合成后仍是那一个容器。
  //   审计也在这里发生：传进去的就是**真正画下去的那个矩阵**（不另算一份，照 KI-102 教训）。
  //
  // ---- D43（2026-10-16 用户：「收缩时会到一个大小后立刻变成一格大小，中间无过程」）----
  //   容器几何与圆角半径**已在上面按形变进度 t 收敛**（面板 → 块），这里只用收敛后的
  //   `fillSrc` / `radiusDip` 作画 —— 与 fillXf 同源，避免"两处各算一份"的分叉。
  // ---- D43：容器几何按形变进度 t 从"面板"收敛到"收起态的块" ----
  //   t = 1 → 面板（展开端，与静止展开态一致）
  //   t = 0 → 块  （收起端，与静止收起态一致）
  //   ⇒ 两端都**精确落在各自的静止态**上，末帧不再硬切。
  //
  //   ⚠⚠ 实现要点（我第一版在这里栽过，如实留痕）：
  //     容器是经 `curXf`（= fillXf，把 fillSrc **逐轴铺满窗口**）画下去的。
  //     若只把 `fillSrc` 改小，容器仍被**拉伸铺满**整个窗口 ⇒ 视觉是"一团圆糊满"，
  //     而不是"缩小的块"（实测 edgeMin=0、不透明 7327 vs 目标 3969）。
  //     ⇒ 正确做法：收敛**画下去的矩形本身**（`containerRect`，窗口坐标），
  //       并把该帧的容器变换改成 **Identity + 居中**，让矩形按自己的尺寸落在窗口里。
  //       这样 t→0 时容器就是"块在窗口中的位置与大小"，与静态收起态逐像素一致。
  //   ⚠ 只改容器，**不碰图标插值**（实测图标带早已逐值收敛；上一轮误判去改图标，越改越偏）。
  //   ⚠ D59（2026-10-21）：本矩形由 `RECT` 改为**浮点** —— 容器是用户看到的玻璃边框，
  //     若仍按整数取整，§57.3 的"末段台阶"会原样留在最显眼的那条边上
  //     （内容按小数缩放、容器按整数跳，等于把台阶从内部搬到了外框）。
  D2D1_RECT_F containerRect = RectF((float)in.layout.panel.left, (float)in.layout.panel.top,
                                    (float)in.layout.panel.right, (float)in.layout.panel.bottom);
  float radiusDip = (float)kPanelRadiusDip;
  bool containerConverged = false;        // true ⇒ 该帧用 Identity 画容器
  //   ⚠ D53b：条件里必须**并上**"收起端过冲"（见 IsCollapseOvershoot 的说明）——
  //     否则过冲帧的容器会退回"面板铺满窗口"（半径 kPanelRadiusDip），与内容一起错。
  // ---- D67（2026-10-23）修「收起末帧圆角跳变」的真正缺口 ----
  //   旧条件 `hasFill && (morphT > 0 || IsCollapseOvershoot)` 漏掉了 **morphT 恰好落在 0** 的帧：
  //   实测（MF_TRACE_RADIUS=1）`hasFill=1 morphT=0.000000 rev=0 conv=0 rDip=30 rect=275x275
  //   vp=95x95` —— 窗口已经是块大小，容器却退回"整块面板矩形（275）"，
  //   画进 95 的窗口后圆角整个跑到窗口外 ⇒ 屏幕上是**方角**（轮廓 i1=2/i3=1/i6=0，
  //   正常帧 9/6/3）。这一帧就是用户看到的"圆角一跳"。
  //   正确判据与 morphT 无关：**只要本帧窗口还在生长（hasFill），容器就必须是收敛几何**；
  //   "用面板矩形 + fillXf 铺满"只对"窗口 == 面板"的静止帧成立（那时 hasFill=false）。
  //   `tt < 0.999` 的内层守卫仍然保留：tt→1（窗口≈面板）时自然回到面板口径，两端连续。
  if (hasFill) {
    const double tt = (in.morphT < 0.0) ? 0.0 : ((in.morphT > 1.0) ? 1.0 : in.morphT);
    // ---- D46：此处**试过**把收敛目标改成 `collapsedIconRect ∪ collapsedLabelRect`，
    //   结果是**错的、已回退**（如实留痕，免得后人再试）：
    //     `collapsedLabelRect` 是"标签的**可用槽位**"（D39 起被夹进 95px 方框，实测 ~95 宽），
    //     **不是**"标签文字的实际包围盒"。与块取并集后容器在终点涨到约 97x87，
    //     而不透明像素 3969 → **7846**，D43 端点保真当场报红。
    //   ⇒ 静止收起态的容器用的是收起布局里的 `layout.icon`（"块∪标签"的**紧**包围盒，62x83），
    //     它既不等于块、也不等于"块∪标签槽位"。要对齐三者必须让 LayoutEngine 额外产出
    //     "收起态**容器**矩形"（单一真源）—— 属下一步的布局改动，本轮不做。
    //   ⚠ 内容越界的问题**不靠**改收敛目标解决，而靠下面"按内容包络撑大容器"（D46 主修法）。
    const RECT blk = in.layout.collapsedIconRect;
    if (blk.right > blk.left && blk.bottom > blk.top && tt < 0.999) {
      // ---- 把"块"映射到**当前窗口** ----
      //   ⚠⚠ 块（collapsedIconRect）与 viewportOverride 在**同一套 layout 坐标**里，
      //     所以正确做法是"块相对 viewport 的偏移"按 viewport 尺寸缩放到窗口 ——
      //     我第一版错把它当"面板局部坐标"再乘面板→窗口的 kx/ky，结果容器被缩小过多
      //     （实测 49x76 vs 目标 62x83，像素只有目标的 40%）。
      const RECT& vp = in.viewportOverride;
      const float vpw = (float)(vp.right - vp.left);
      const float vph = (float)(vp.bottom - vp.top);
      //  D59：映射目标改用**浮点视口**（vw×vh + 偏移 vl/vt），与 fillXf 同一口径。
      const float kx = (vpw > 0.0f) ? (vw / vpw) : 1.0f;   // viewport → 当前视口
      const float ky = (vph > 0.0f) ? (vh / vph) : 1.0f;
      // 块相对 viewport 的偏移（layout 坐标）→ 乘 kx/ky 得窗口坐标
      const float exL = vl + (float)(blk.left - vp.left) * kx;
      const float exT = vt + (float)(blk.top - vp.top) * ky;
      const float exR = vl + (float)(blk.right - vp.left) * kx;
      const float exB = vt + (float)(blk.bottom - vp.top) * ky;
      // 收敛：从"铺满视口"插值到"块映射到视口后的矩形"
      const float mL = vl, mT = vt, mR = vl + vw, mB = vt + vh;
      const float u = (float)(1.0 - tt);
      containerRect = RectF(mL + (exL - mL) * u, mT + (exT - mT) * u,
                            mR + (exR - mR) * u, mB + (exB - mB) * u);
      // 圆角半径：与**静态收起态同源** —— 那里用 `块宽/4`（60px 块 ⇒ 15px）。
      //   ⚠ 不是 kCollapsedRadiusDip（24 DIP）—— 那个是给"块∪标签包围盒"用的；
      //     混用会让终点容器与静态态半径不一致（实测画面偏圆）。
      const float blkW = (float)(blk.right - blk.left);
      const float radiusAtEnd = blkW / 4.0f;              // px（与静态路径同式）
      radiusDip = (float)(kPanelRadiusDip * scale * tt + radiusAtEnd * (1.0 - tt));
      containerConverged = true;
    }
  }
  const float radiusDipFinal = radiusDip;
  auto drawPanelContainer = [&](const D2D1::Matrix3x2F& xf) {
    // ⚠ 半径单位：容器画在**窗口坐标**（Identity）时要用 px；
    //   经 fillXf（局部→窗口）时要用 DIP×scale。故这里按是否收敛分别处理。
    const float radiusPx = containerConverged ? radiusDipFinal : radiusDipFinal * scale;
    // ⚠⚠ 两套坐标系，别混（我第一版就在这里错）：
    //   · 收敛分支（containerConverged）：containerRect 已是**窗口坐标** ⇒ **不减 origin**，
    //     且该帧用 Identity 变换 ⇒ 直接用。
    //   · 未收敛（静止/普通展开态）：containerRect = in.layout.panel，是 **layout 坐标**
    //     ⇒ 必须减 origin（RoundedLocal 的既有语义），且变换是 curXf/fillXf。
    const D2D1_RECT_F cr = containerConverged ? containerRect : ToLocalF(containerRect, origin);
    const D2D1_ROUNDED_RECT panelRR = D2D1::RoundedRect(cr, radiusPx, radiusPx);
    const bool appleLook = (in.glassStyle == RenderInput::GlassStyle::AppleFolder);
    const bool sampleLook = (in.glassStyle == RenderInput::GlassStyle::Sample);
    // Apple 试验：连续圆角路径（默认路径不创建；命中测试/断言仍走圆弧口径）
    ComPtr<ID2D1PathGeometry> sqBase, sqInner;
    if (appleLook && impl_->d2d) {
      sqBase = MakeSquirclePath(impl_->d2d.Get(), panelRR.rect, radiusPx);
      const D2D1_RECT_F inRect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                                            panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
      sqInner = MakeSquirclePath(impl_->d2d.Get(), inRect, std::max(0.0f, radiusPx - 1.0f));
    }

    // ---- B7a-2：玻璃背板（已 blur + saturation 的 BGRA）----
    //   ⚠ 必须在 **Identity** 下画：背板是"屏幕上的真实像素"，窗口长大时应当**原地露出更多桌面**，
    //     而不是跟着容器一起缩放（B7a-2 B 段复检发现：画在 xf 内会把壁纸整体拉大，观感是"背景在放大"）。
    //   做法：把当前容器矩形经 xf 映射到窗口坐标 → 用它做圆角裁剪；背板本身按
    //   `screen - origin` 原样落位（Identity），于是只有"裁剪窗口"在长大。
    // cr（局部坐标）→ 窗口坐标。背板裁剪框与玻璃贴图**共用这一份映射**（不各算一遍）。
    auto xfRect = [&](const D2D1_RECT_F& r) {
      const float xs[4] = {r.left, r.right, r.left, r.right};
      const float ys[4] = {r.top, r.top, r.bottom, r.bottom};
      float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
      for (int i = 0; i < 4; ++i) {
        const float x = xs[i] * xf._11 + ys[i] * xf._21 + xf._31;
        const float y = xs[i] * xf._12 + ys[i] * xf._22 + xf._32;
        minx = std::min(minx, x);
        miny = std::min(miny, y);
        maxx = std::max(maxx, x);
        maxy = std::max(maxy, y);
      }
      return RectF(minx, miny, maxx, maxy);
    };
    if (in.backdrop.valid()) {
      const D2D1_RECT_F wr = xfRect(cr);
      const float rs = 0.5f * (std::fabs(xf._11) + std::fabs(xf._22));
      const D2D1_ROUNDED_RECT clipRR = D2D1::RoundedRect(wr, radiusPx * rs, radiusPx * rs);
      ComPtr<ID2D1RoundedRectangleGeometry> geo;
      ID2D1Geometry* clipGeo = (appleLook && sqBase) ? (ID2D1Geometry*)sqBase.Get() : nullptr;
      if (!clipGeo && impl_->d2d &&
          SUCCEEDED(impl_->d2d->CreateRoundedRectangleGeometry(clipRR, geo.GetAddressOf()))) {
        clipGeo = geo.Get();
      }
      if (clipGeo) {
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        DrawBackdropBitmap(rt, in.backdrop, origin, clipGeo);
      }
    }
    rt->SetTransform(xf);
    // ---- 2026-10-22 iOS 26：**整块玻璃改走逐像素合成** ----
    //   （透镜弯折 + 三通道色散 + 法线驱动的镜面环 + 贴轮廓的内阴影 + squircle 掩码）
    //   为什么要按"终态面板几何"做缓存：透镜是逐像素的，动画期每帧重算会吃光帧预算；
    //   而玻璃变小本来就该按比例变浅 ⇒ 把一张终态贴图缩进当前容器矩形，物理与性能都对。
    //   ⚠ 必须在 Identity 下画：贴图里的位移量是按**屏幕像素**标定的，
    //     再叠一次 xf 会把折射带整体拉长（观感从"边缘弯了"退化成"边缘糊了"）。
    bool plateDrawn = in.noGlassBody;   // G4：内容层不画玻璃体（GPU 玻璃层提供）
    {
      const RECT panel = in.layout.panel;
      const int pw = panel.right - panel.left;
      const int ph = panel.bottom - panel.top;
      const float nominalRadiusPx = (float)kPanelRadiusDip * scale;
      if (!in.noGlassBody && pw > 8 && ph > 8) {
        const uint32_t stamp = BackdropStamp(in.backdrop);
        // ⚠ 坐标口径：`layout` 全部是**屏幕坐标**（origin 只是"屏幕 → 窗口"的平移量）。
        //   背板也是按 `bd.screenRect - origin` 落位的，所以这里的采样矩形直接用 panel，
        //   **不能**再加 origin —— 那会把透镜错开一个窗口宽，边缘采到面板外的错误位置。
        const RECT pscr = panel;
        const bool sameScreen = impl_->plateScreen.left == pscr.left &&
                                impl_->plateScreen.top == pscr.top &&
                                impl_->plateScreen.right == pscr.right &&
                                impl_->plateScreen.bottom == pscr.bottom;
        // 失效判据：有抓帧服务时用**序号**（每交付一帧就变，精确）；
        //   没有服务（seq 恒 0）时才退回稀疏像素戳。
        //   ⚠ 只用像素戳会漏"背后窗口在动但没碰到 16 个采样点"⇒ 玻璃停在旧画面。
        const bool contentChanged = (in.backdropSeq != 0)
                                        ? (impl_->plateSeq != in.backdropSeq)
                                        : (impl_->plateStamp != stamp);
        // D70：形变期**跳过**这张静止贴图的重建 —— 形变帧画的是上面 D68 的"按当前容器
        //   逐帧合成"，这张 275 贴图根本不被使用；而背板序号在动画期会变（30fps），
        //   跟着重建等于每帧多付 2–3ms（用户实测"过渡动画不流畅"）。动画停在终态的那一帧
        //   走静止路径，条件自然重新生效、一次性补建。
        const bool morphingNow = (in.morphT > 0.0 || IsCollapseOvershoot(in));
        bool rebuild = !impl_->plateBmp ||
                       (!morphingNow && (impl_->plateW != pw || impl_->plateH != ph ||
                       std::fabs(impl_->plateRadiusPx - nominalRadiusPx) > 0.25f ||
                       std::fabs(impl_->plateStrength - in.glassStrength) > 1.0e-4f ||
                       std::fabs(impl_->plateBlur - in.backdropBlur) > 1.0e-4f ||
                       std::fabs(impl_->plateOpacity - in.glassOpacity) > 1.0e-4f ||
                       std::fabs(impl_->plateVeil - in.veilStrength) > 1.0e-4f ||
                       contentChanged || !sameScreen));
        // ⚠ 2026-10-22 试过"形变期不重建"来省预算，**已撤回**：
        //   形变期的容器矩形每帧在变，复用上一帧的贴图会让"背板屏幕对齐"当场破
        //   （门禁实测竖线落在 15 而不是 29）。省 3–5ms/帧 不值这个正确性代价。
        //   要用性能换，只能换呈现 API（GPU 贴图 + 位移着色器），不能在这里做局部优化。
        if (rebuild) {
          PlateSpec spec;
          spec.w = pw;
          spec.h = ph;
          spec.panelScreen = pscr;
          spec.radiusPx = nominalRadiusPx;
          spec.scale = scale;
          spec.look = LookForInput(in);
          spec.opacity = in.glassOpacity;
          std::vector<uint8_t> px;
          if (ComposeGlass(in.backdrop, spec, &px)) {
            const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            ComPtr<ID2D1Bitmap> bmp;
            if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)pw, (UINT32)ph), px.data(),
                                           (UINT32)pw * 4, props, bmp.GetAddressOf()))) {
              impl_->plateBmp = bmp;
              impl_->plateW = pw;
              impl_->plateH = ph;
              impl_->plateRadiusPx = nominalRadiusPx;
              impl_->plateStrength = in.glassStrength;
              impl_->plateBlur = in.backdropBlur;
              impl_->plateOpacity = in.glassOpacity;
              impl_->plateVeil = in.veilStrength;
              impl_->plateStamp = stamp;
              impl_->plateSeq = in.backdropSeq;
              impl_->plateScreen = pscr;
            }
          }
        }
        if (impl_->plateBmp) {
          // ⚠ 落位口径（2026-10-22 门禁当场抓到过一次真回归）：
          //   贴图必须**按它在屏幕上的矩形**落位，不能缩放进当前容器矩形。
          //   缩进去的后果是"形变期背景跟着放大"—— B7a-2 B 段复检已经定性过这条路是错的
          //   （观感是壁纸在膨胀，而不是玻璃在长大）。形变期正确的做法是：
          //   玻璃**原地**铺着，用当前容器的形状去**裁**它 ⇒ 露出的桌面始终 1:1。
          const D2D1_RECT_F dst = ToLocalF(RectF((float)panel.left, (float)panel.top,
                                                 (float)panel.right, (float)panel.bottom),
                                           origin);
          const bool needClip = (in.morphT > 0.0 || IsCollapseOvershoot(in));
          if (!needClip) {
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            rt->DrawBitmap(impl_->plateBmp.Get(), dst, 1.0f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt->SetTransform(xf);
            plateDrawn = true;
          } else {
            // ---- D68（2026-10-23，用户裁定）：形变期玻璃改为**按当前容器尺寸逐帧合成** ----
            //   旧做法（铺终态 275 贴图 + 圆弧裁剪）实测两大问题（用户原话：
            //   「贴图还只有初始和最后有」）：
            //     ① 中段看到的是大玻璃**中间一小块** —— 透镜带/镜面环/内阴影全按 275 标定，
            //        在 95px 窗口里全在窗外 ⇒ 玻璃观感只有首末两态有，中段是"平面裁剪"；
            //     ② 裁剪是圆弧、两端掩码是 squircle，不同族 ⇒ 圆角在过渡中"换形状"。
            //   新做法：每帧以**当前容器矩形**为 spec 出一张新玻璃（squircle 掩码 +
            //     当前插值半径），Identity 下 1:1 落位，**不再裁剪** —— 玻璃随窗口一起"长"。
            //     背板采样按容器的屏幕矩形对齐 ⇒ 露出的桌面始终 1:1（B7a-2 B 段结论保留，
            //     不会出现"壁纸跟着放大"）。
            //   成本：≤275×275 ≈ 7.6 万像素 ≈ 2–3ms/帧（14.7 万像素实测 2–5ms），
            //     动画约 15 帧；B7c 实测帧瓶颈在 vsync 等待 ⇒ 预算有余。
            //   端点连续：tt→1 与静止面板贴图同参；tt→0 与收起块贴图同一半径公式（块宽/4）。
            bool morphGlassDrawn = false;
            if (containerConverged && impl_->d2d) {
              const float cwW = containerRect.right - containerRect.left;
              const float cwH = containerRect.bottom - containerRect.top;
              const int iw = (int)(cwW + 0.5f);
              const int ih = (int)(cwH + 0.5f);
              if (iw > 8 && ih > 8) {
                // ---- D72 重组缓存：命中则缩放绘制，不重合成 ----
                const bool cacheHit =
                    impl_->morphBmp &&
                    std::fabs((float)iw - (float)impl_->morphW) <= 8.0f &&
                    std::fabs((float)ih - (float)impl_->morphH) <= 8.0f &&
                    std::fabs(radiusPx - impl_->morphRadius) <= 4.0f &&
                    std::fabs(in.glassStrength - impl_->morphStrength) < 1.0e-3f &&
                    std::fabs(in.backdropBlur - impl_->morphBlur) < 1.0e-3f &&
                    std::fabs(in.glassOpacity - impl_->morphOpacity) < 1.0e-4f &&
                    std::fabs(in.veilStrength - impl_->morphVeil) < 1.0e-4f;
                if (cacheHit) {
                  rt->SetTransform(D2D1::Matrix3x2F::Identity());
                  rt->DrawBitmap(impl_->morphBmp.Get(), containerRect, 1.0f,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                  rt->SetTransform(xf);
                  morphGlassDrawn = true;
                  plateDrawn = true;
                }
                // ---- D72b：形变期**半分辨率合成** ----
                //   收缩早期尺寸步长 >8px ⇒ 每帧都缓存未命中，275² 全分辨率合成 3.65ms
                //   把工作顶过 8.33ms 合成边界（实测收缩前 3 帧连续 16–17ms 间隔）。
                //   玻璃 = 中性基底 + 边带渐变（无背板），2× 放大只让边缘柔化 ~2px，
                //   运动中不可辨；静止端点走全分辨率路径不受影响。
                //   ⚠ 绝对像素值（band/rim/innerShadow）按同比例减半 ⇒ 放大后与全分辨率同宽。
                const bool halfRes = (iw * ih > 150 * 150);
                const int cw = halfRes ? (iw + 1) / 2 : iw;
                const int ch = halfRes ? (ih + 1) / 2 : ih;
                const float geomScale = halfRes ? (float)cw / (float)iw : 1.0f;
                PlateSpec spec;
                spec.w = cw;
                spec.h = ch;
                // 容器矩形是**窗口坐标**浮点（收敛分支口径）⇒ 加回 origin 得屏幕矩形，
                //   背板按它对齐采样。宽高用 iw/ih 回填，保证与贴图像素一一对应。
                spec.panelScreen.left = in.viewportOverride.left + (LONG)std::floor(containerRect.left);
                spec.panelScreen.top = in.viewportOverride.top + (LONG)std::floor(containerRect.top);
                spec.panelScreen.right = spec.panelScreen.left + iw;
                spec.panelScreen.bottom = spec.panelScreen.top + ih;
                spec.radiusPx = radiusPx * geomScale;   // 与容器几何同一半径 ⇒ 轮廓与掩码同族同值
                spec.scale = scale * geomScale;
                spec.look = LookForInput(in);
                spec.opacity = in.glassOpacity;
                std::vector<uint8_t> px;
                const bool composed = !cacheHit && ComposeGlass(in.backdrop, spec, &px);
                if (composed) {
                  const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                  ComPtr<ID2D1Bitmap> bmp;
                  if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)cw, (UINT32)ch), px.data(),
                                                 (UINT32)cw * 4, props, bmp.GetAddressOf()))) {
                    rt->SetTransform(D2D1::Matrix3x2F::Identity());
                    // 贴图自带 squircle 掩码 ⇒ 1:1 落位即可，不需要任何裁剪层
                    rt->DrawBitmap(bmp.Get(), containerRect, 1.0f,
                                   D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    rt->SetTransform(xf);
                    impl_->morphBmp = bmp;
                    impl_->morphW = iw;
                    impl_->morphH = ih;
                    impl_->morphRadius = radiusPx;
                    impl_->morphStrength = in.glassStrength;
                    impl_->morphBlur = in.backdropBlur;
                    impl_->morphOpacity = in.glassOpacity;
                    impl_->morphVeil = in.veilStrength;
                    morphGlassDrawn = true;
                    plateDrawn = true;   // 新玻璃已含全部观感 ⇒ 跳过旧叠层
                  }
                }
              }
            }
            if (!morphGlassDrawn) {
              // 兜底（合成失败 / 未收敛的 tt→1 帧）：旧的"铺终态贴图 + 圆弧裁剪"路径
              ComPtr<ID2D1RoundedRectangleGeometry> pgeo;
              if (impl_->d2d && SUCCEEDED(impl_->d2d->CreateRoundedRectangleGeometry(
                                    D2D1::RoundedRect(cr, radiusPx, radiusPx), pgeo.GetAddressOf()))) {
                ComPtr<ID2D1Layer> clayer;
                if (SUCCEEDED(rt->CreateLayer(nullptr, clayer.GetAddressOf()))) {
                  rt->SetTransform(D2D1::Matrix3x2F::Identity());
                  rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), pgeo.Get()),
                                clayer.Get());
                  rt->DrawBitmap(impl_->plateBmp.Get(), dst, 1.0f,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                  rt->PopLayer();
                  rt->SetTransform(xf);
                  plateDrawn = true;
                }
              }
            }
          }
        }
      }
    }
    // 旧的一套叠层（样板 specular / 染色 / 描边 / 高光 / 内阴影 / 外投影）在贴图生效时**整体跳过**。
    //   ⚠ 连那两圈"外投影描边"也一并跳过（它们原本是外投影的近似），所以贴图路径目前**没有外投影**。
    //     TODO(iOS26)：外投影落在轮廓之外，而窗口矩形恰好等于面板包围盒 ⇒ 会被裁掉。
    //     正解是 LayoutEngine 给窗口留出投影边距，然后把两层软阴影并进贴图；属下一阶段改动。
    //     现在贴图路径的"悬浮感"靠内阴影 + 底缘反射给，视觉上不至于贴死。
    if (!plateDrawn) {
    auto fillShape = [&](ID2D1Brush* b) {
      if (appleLook && sqBase) {
        rt->FillGeometry(sqBase.Get(), b);
      } else {
        rt->FillRoundedRectangle(panelRR, b);
      }
    };
    auto strokeBase = [&](ID2D1Brush* b, float w) {
      if (appleLook && sqBase) {
        rt->DrawGeometry(sqBase.Get(), b, w);
      } else {
        rt->DrawRoundedRectangle(panelRR, b, w);
      }
    };
    // ---- 2026-10-22：样板镜面层（@avenra/liquid-glass `computeSpecular`）----
    //   库的滤镜链：blur → 位移 → 饱和 → **镜面层 screen 叠加（slope .80）**。
    //   对白色高光，screen 与普通 alpha 合成等价；这里在 tint **之前**画，符合库的叠层顺序。
    if (sampleLook) {
      const int sw = (int)std::lround(panelRR.rect.right - panelRR.rect.left);
      const int sh = (int)std::lround(panelRR.rect.bottom - panelRR.rect.top);
      if (sw > 0 && sh > 0) {
        if (!impl_->specularBmp || impl_->specularW != sw || impl_->specularH != sh ||
            std::fabs(impl_->specularRadius - radiusPx) > 0.5f) {
          std::vector<uint8_t> buf;
          if (BuildSpecularImage(sw, sh, radiusPx, &buf)) {
            const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_STRAIGHT));
            ComPtr<ID2D1Bitmap> bmp;
            if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)sw, (UINT32)sh), buf.data(),
                                           (UINT32)sw * 4, props, bmp.GetAddressOf()))) {
              impl_->specularBmp = bmp;
              impl_->specularW = sw;
              impl_->specularH = sh;
              impl_->specularRadius = radiusPx;
            }
          }
        }
        if (impl_->specularBmp) {
          ComPtr<ID2D1RoundedRectangleGeometry> sgeo;
          if (impl_->d2d &&
              SUCCEEDED(impl_->d2d->CreateRoundedRectangleGeometry(panelRR, sgeo.GetAddressOf()))) {
            ComPtr<ID2D1Layer> slayer;
            if (SUCCEEDED(rt->CreateLayer(nullptr, slayer.GetAddressOf()))) {
              rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), sgeo.Get()), slayer.Get());
              rt->DrawBitmap(impl_->specularBmp.Get(), panelRR.rect, 0.80f,
                             D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
              rt->PopLayer();
            }
          }
        }
      }
    }
    {
      D2D1_GRADIENT_STOP stops[2]{};
      stops[0].position = 0.0f;
      stops[0].color = Rgba(16, 17, 22, 0.30f);
      stops[1].position = 1.0f;
      stops[1].color = Rgba(16, 17, 22, 0.16f);
      ComPtr<ID2D1GradientStopCollection> coll;
      if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, coll.GetAddressOf()))) {
        ComPtr<ID2D1LinearGradientBrush> lg;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp{};
        lp.startPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.top);
        lp.endPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.bottom);
        if (SUCCEEDED(rt->CreateLinearGradientBrush(lp, coll.Get(), lg.GetAddressOf()))) {
          fillShape(lg.Get());
        }
      }
    }
    brush->SetColor(Rgba(255, 255, 255, 0.07f));
    fillShape(brush.Get());
    if (appleLook) {
      // Apple 控制中心：玻璃体更暗、更"实"（在 blur 背板上再压一层冷黑）。
      //   参考图里控制中心的玻璃是"深色磨砂"；只加 .12 在浅色壁纸上仍偏透，故取 .24。
      brush->SetColor(Rgba(8, 10, 16, 0.06f));
      fillShape(brush.Get());
      // 方向性边光：左上最亮 → 右下几乎消失（Apple 玻璃的主高光不是均匀描边）。
      D2D1_GRADIENT_STOP rs[3]{};
      rs[0].position = 0.0f;
      rs[0].color = Rgba(255, 255, 255, 0.55f);
      rs[1].position = 0.45f;
      rs[1].color = Rgba(255, 255, 255, 0.20f);
      rs[2].position = 1.0f;
      rs[2].color = Rgba(255, 255, 255, 0.08f);
      ComPtr<ID2D1GradientStopCollection> rcoll;
      if (SUCCEEDED(rt->CreateGradientStopCollection(rs, 3, rcoll.GetAddressOf()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES rp{};
        rp.startPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.top);
        rp.endPoint = D2D1::Point2F(panelRR.rect.right, panelRR.rect.bottom);
        ComPtr<ID2D1LinearGradientBrush> rb;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(rp, rcoll.Get(), rb.GetAddressOf()))) {
          strokeBase(rb.Get(), 1.25f);
        }
      }
    } else {
      brush->SetColor(Rgba(255, 255, 255, 0.34f));
      rt->DrawRoundedRectangle(panelRR, brush.Get(), 1.0f);
    }
    // ---- B7a-2 保底材质：顶缘内高光 + 边缘镜面 ----
    //   契约：UI-v8 §3 tokens `--glass-hi: inset 0 1px 1px rgba(255,255,255,.60)`；
    //   镜面强度 = `specularSlope`（soft = 0.80）。这里不依赖抓帧，纯自绘：
    //   在描边内侧再画一圈**竖向渐变**的 1px 描边 —— 顶部亮（.55 × slope）、底部几乎为零，
    //   视觉上等价于"顶缘高光 + 边缘镜面"，且不会在深色壁纸上"化开"。
    {
      const float spec = appleLook ? 0.90f : (sampleLook ? 1.09f : 0.80f);
      D2D1_GRADIENT_STOP hs[3]{};
      hs[0].position = 0.0f;
      hs[0].color = Rgba(255, 255, 255, 0.55f * spec);
      hs[1].position = 0.22f;
      hs[1].color = Rgba(255, 255, 255, 0.16f * spec);
      hs[2].position = 1.0f;
      hs[2].color = Rgba(255, 255, 255, 0.02f * spec);
      ComPtr<ID2D1GradientStopCollection> hcoll;
      if (SUCCEEDED(rt->CreateGradientStopCollection(hs, 3, hcoll.GetAddressOf()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES hp{};
        hp.startPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.top);
        hp.endPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.bottom);
        ComPtr<ID2D1LinearGradientBrush> hg;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(hp, hcoll.Get(), hg.GetAddressOf()))) {
          D2D1_ROUNDED_RECT inner = panelRR;
          inner.rect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                                   panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
          inner.radiusX = std::max(0.0f, panelRR.radiusX - 1.0f);
          inner.radiusY = std::max(0.0f, panelRR.radiusY - 1.0f);
          if (appleLook && sqInner) {
            rt->DrawGeometry(sqInner.Get(), hg.Get(), 1.25f);
          } else {
            rt->DrawRoundedRectangle(inner, hg.Get(), appleLook ? 1.5f : 1.0f);
          }
        }
      }
    }
    if (sampleLook) {
      // 样板 `--glass-lo: inset 0 -1px 2px rgba(0,0,0,.28)`：底缘 1px 压暗
      D2D1_ROUNDED_RECT inner = panelRR;
      inner.rect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                               panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
      inner.radiusX = std::max(0.0f, panelRR.radiusX - 1.0f);
      inner.radiusY = std::max(0.0f, panelRR.radiusY - 1.0f);
      D2D1_GRADIENT_STOP bs[2]{};
      bs[0].position = 0.0f;   // 底
      bs[0].color = Rgba(0, 0, 0, 0.28f);
      bs[1].position = 1.0f;   // 顶
      bs[1].color = Rgba(0, 0, 0, 0.0f);
      ComPtr<ID2D1GradientStopCollection> bcoll;
      if (SUCCEEDED(rt->CreateGradientStopCollection(bs, 2, bcoll.GetAddressOf()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES bp{};
        bp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom);
        bp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.top);
        ComPtr<ID2D1LinearGradientBrush> db;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(bp, bcoll.Get(), db.GetAddressOf()))) {
          rt->DrawRoundedRectangle(inner, db.Get(), 1.5f);
        }
      }
    }
    if (appleLook) {
      D2D1_ROUNDED_RECT inner = panelRR;
      inner.rect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                               panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
      inner.radiusX = std::max(0.0f, panelRR.radiusX - 1.0f);
      inner.radiusY = std::max(0.0f, panelRR.radiusY - 1.0f);
      D2D1_GRADIENT_STOP bs[2]{};
      bs[0].position = 0.0f;   // 底
      bs[0].color = Rgba(0, 0, 0, 0.22f);
      bs[1].position = 1.0f;   // 顶
      bs[1].color = Rgba(0, 0, 0, 0.0f);
      ComPtr<ID2D1GradientStopCollection> bcoll;
      if (SUCCEEDED(rt->CreateGradientStopCollection(bs, 2, bcoll.GetAddressOf()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES bp{};
        bp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom);
        bp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.top);
        ComPtr<ID2D1LinearGradientBrush> db;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(bp, bcoll.Get(), db.GetAddressOf()))) {
          if (appleLook && sqInner) {
            rt->DrawGeometry(sqInner.Get(), db.Get(), 1.25f);
          } else {
            rt->DrawRoundedRectangle(inner, db.Get(), 1.5f);
          }
        }
      }
      // 外侧柔光：两层极低 alpha，模拟玻璃周围的光晕（控制中心在深色壁纸上有这一圈）
      for (int i = 1; i <= 2; ++i) {
        D2D1_ROUNDED_RECT g = panelRR;
        const float e = 0.8f * (float)i;
        g.rect = D2D1::RectF(panelRR.rect.left - e, panelRR.rect.top - e,
                             panelRR.rect.right + e, panelRR.rect.bottom + e);
        g.radiusX = panelRR.radiusX + e;
        g.radiusY = panelRR.radiusY + e;
        brush->SetColor(Rgba(255, 255, 255, i == 1 ? 0.06f : 0.02f));
        if (appleLook && impl_->d2d) {
          ComPtr<ID2D1PathGeometry> gp =
              MakeSquirclePath(impl_->d2d.Get(), g.rect, g.radiusX);
          if (gp) {
            rt->DrawGeometry(gp.Get(), brush.Get(), 1.0f);
            continue;
          }
        }
        rt->DrawRoundedRectangle(g, brush.Get(), 1.0f);
      }
      // 外侧投影：向下 3/6px 的两层暗描边（无 D2D Shadow effect 时的近似；
      //   控制中心在浅色壁纸上能看到玻璃下方的暗边）
      for (int i = 1; i <= 2; ++i) {
        D2D1_ROUNDED_RECT s = panelRR;
        const float dy = 2.0f * (float)i;
        s.rect = D2D1::RectF(panelRR.rect.left, panelRR.rect.top + dy, panelRR.rect.right,
                             panelRR.rect.bottom + dy);
        brush->SetColor(Rgba(0, 0, 0, i == 1 ? 0.08f : 0.04f));
        if (appleLook && impl_->d2d) {
          ComPtr<ID2D1PathGeometry> gp =
              MakeSquirclePath(impl_->d2d.Get(), s.rect, s.radiusX);
          if (gp) {
            rt->DrawGeometry(gp.Get(), brush.Get(), 2.0f);
            continue;
          }
        }
        rt->DrawRoundedRectangle(s, brush.Get(), 2.0f);
      }
    }
    }  // if (!plateDrawn)
    // 审计：局部矩形四角与半径经**同一个矩阵**映射到 viewport（缩放矩阵下半径按 |_11|/|_22| 缩放）
    const D2D1_RECT_F pl = panelRR.rect;
    const float x0 = pl.left * xf._11 + pl.top * xf._21 + xf._31;
    const float y0 = pl.left * xf._12 + pl.top * xf._22 + xf._32;
    const float x1 = pl.right * xf._11 + pl.bottom * xf._21 + xf._31;
    const float y1 = pl.right * xf._12 + pl.bottom * xf._22 + xf._32;
    // 审计半径必须与**真正画下去的**一致（D43 起半径随形变收敛；不同步会报出与画面
    //   不符的半径 ⇒ 假告警）。同样按"是否走 Identity"区分单位。
    const float rr = containerConverged ? radiusDipFinal : radiusDipFinal * scale;
    AuditContainer(x0, y0, x1, y1, rr * (xf._11 < 0 ? -xf._11 : xf._11),
                   rr * (xf._22 < 0 ? -xf._22 : xf._22));
  };
  const D2D1::Matrix3x2F curXf = (hasFill ? fillXf : D2D1::Matrix3x2F::Identity());

  if (!in.collapsed) {
    // ================= 条目 =================
    // ⚠ D46：容器的**绘制调用**已下移到"内容包络算完之后"（见下方 D46 段）——
    //   否则容器先按收敛尺寸画下，就没机会被撑到"能装下内容"。
    const float iconPx = kIconDip * scale;
    const float tileDip = (float)LayoutEngine::kTileDip * scale;
    // ---- D32：条目偏移必须用**真实格子**的尺寸，不能用固定 pitch ----
    //   格距改为桌面格步后（本机 95×128），`kTileDip`（= 92 DIP 的 pitch）既不是格宽也不是格高：
    //     用它算"图标在格内居中"会横向偏 (95−115)/2 = −10px；更糟的是它**碰巧**在旧口径下等于
    //     格宽（旧格宽 == 旧 pitch == 115px），所以这个错误在改动前**看不见**（属 KI-115 同族：
    //     夹具/实现里把两个恰好相等的量当成同一个量）。
    //   ⇒ 改从 layout.cells[0] 现算格宽/格高；没有格子（空态/未上页）时回退旧 pitch。
    const float cellW = (in.layout.cellCount > 0)
                            ? (float)(in.layout.cells[0].right - in.layout.cells[0].left)
                            : tileDip;
    // 图标在格内的横向偏移：有格步时与引擎/桌面同款（StepOffsetPx，块居中于**格步**），
    //   否则回退 (格宽 − 块)/2 的旧口径。纵向仍是"贴顶 + 6 DIP"（D24 实测桌面口径）。
    //   ⚠ 这里传的是**物理像素**（cellW 与 iconPx 都已是 px）—— StepOffsetPx 的单位是 px，
    //     引擎里那张表同样用 px（LayoutInput 的 anchor/graphicPx 都是 px）。
    // ---- v9：格内图标偏移**取引擎报出的那份**（= 面板边距 M），不再自行推导 ----
    //   为什么必须读引擎的：面板边距 M 与格内偏移必须是**同一个值**（否则内容溢出面板，
    //   见 LayoutEngine::PanelMarginPx 注释）；两处各推一遍必然分叉（KI-102 同族教训）。
    //   引擎没报（老调用/未给格步）时回退旧的"格内居中"口径。
    const bool hasCellOffset = (in.layout.cellOffsetPx > 0);
    const float iconOffX = hasCellOffset ? (float)in.layout.cellOffsetPx
                                         : ((cellW - iconPx) / 2.0f);
    // ---- D36（用户：「优化缩放过程中出现的不等距问题」）----
    //   ⚠ 旧值 `iconOffY = 6 DIP`（= kCollapsedTopPadDip）是**收起态**口径：
    //     "块贴格顶、下方留给名称与桌面标签行"。展开态沿用它 ⇒ 内容整体偏上，
    //     实测终态帧上下留白 25 vs 21（mock 复算偏差 +14px）—— 正是用户看到的"四周不等距"。
    //   ⇒ 展开态改为"**内容块（图标＋间隙＋名称）在格内垂直居中**"，
    //     实现抽到 `ExpandedIconOffsetY()`（单一真源，探针与引擎都从这里取）。
    //   ⚠ 格高必须用**真实格子**的（cells[0]），不能用 cellW —— 方形口径下二者相等，
    //     但非方形口径（回退路径）下不等；用错会让"居中"变成"按宽居中"。
    const float cellH = (in.layout.cellCount > 0)
                            ? (float)(in.layout.cells[0].bottom - in.layout.cells[0].top)
                            : tileDip;
    const float iconOffY = ExpandedIconOffsetY(cellH, scale);
    const int n = (int)in.items.size();

    // ================= D46：内容包络 → 把容器撑到装得下它 =================
    // 用户：「內部和外部的速度可以调整一下，尽量让内部始终在外框里面」。
    //   实测问题（本轮，逐帧量）：形变中段**图标顶部越出玻璃框最多 10px**
    //     （p40%：容器 124x118、内容 106x100；左-6 上**+10** 右-12 下-28）。
    //   根因**不是**"容器太小"，而是**容器与内容不同心**：
    //     · 容器按 `t` 从"窗口"收敛到"收起态的块∪标签"，其**中心**由那两端的中心插值决定；
    //     · 内容每帧由 MA(收起包围盒→窗口) 与 MB(面板→窗口) 两张映射各自定位后插值，
    //       其**中心**是另一条轨迹。
    //     两条轨迹不重合 ⇒ 即使容器"面积够大"，内容仍会从某一侧探出去。
    //   ⇒ 唯一有保证的做法：**先把内容包络算出来，再把容器撑到包含它**（只扩不缩）。
    //     这样两端点不受影响（端点上内容本来就在容器内），中途则恒有 内容 ⊆ 容器。
    //
    //   ⚠ 几何**只有这一处实现**（`itemBoxAt`）：容器包络与下面的绘制循环共用它 ——
    //     两处各写一遍必然分叉（KI-102 同族，本项目已多次踩过）。
    struct Map { float s, ox, oy; };
    auto mkMap = [&](const RECT& src) -> Map {
      const D2D1_RECT_F f = ToLocal(src, origin);
      const float fw = f.right - f.left, fh = f.bottom - f.top;
      // ⚠ D59：映射目标 = **浮点视口**（vw×vh，左上角 vl/vt）—— 与 fillXf 同一口径，
      //   否则"容器按小数铺、内容按整数铺"⇒ 内容相对容器轻微错位（且后段仍是台阶）。
      const float fx = (fw > 0.0f) ? (vw / fw) : 1.0f;
      const float fy = (fh > 0.0f) ? (vh / fh) : 1.0f;
      const float s = (fx < fy) ? fx : fy;
      Map m;
      m.s = s;
      m.ox = (vw - fw * s) * 0.5f + vl - f.left * s;
      m.oy = (vh - fh * s) * 0.5f + vt - f.top * s;
      return m;
    };
    //   ⚠ D53b：`morphT < 0`（收起端过冲）也算"在形变路径上"——判据若只写 `morphT > 0`，
    //     这些帧会掉进下面的恒等兜底分支（MA/MB = 恒等 ⇒ 内容按原始 layout 坐标画），
    //     实测表现为"收起动画后半段画出被裁的面板内容"（用户上报）。
    // ---- D67（2026-10-23）：与容器同一个缺口 —— `morphT` 恰好落在 0 的帧必须仍算"形变中" ----
    //   实测（收起末 2~3 帧）：`hasFill=1 morphT=0` ⇒ 旧判据 false ⇒ 走**常规面板条目循环**，
    //   把 9 个面板格按面板坐标画进 95px 的窗口（被窗口裁成"九宫格塞满方块"），
    //   且材质换成"无背板白玻璃"⇒ 观感是"最后一下突然变方、变白"。
    //   判据改为：**只要窗口还在生长（hasFill），本趟就是形变单趟**。
    const bool morphHere = hasFill || in.morphT > 0.0 || IsCollapseOvershoot(in);
    // ---- D53：mt 允许**大于 1**（形变外推 = 过冲），只夹下界与一个防御上界 ----
    //   ⚠ 旧写法 `clamp(mt, 0, 1)` 让 p>1 时内容停在终点位置、而窗口已按 p 长大
    //     ⇒ "外框在动、内部不动"（正是用户抱怨的"内部没有跟外框一起"的反面）。
    //   ⚠ 收起方向的过冲表现为 mt = 1−p < 0 ⇒ 仍夹到 0（内容停在收起端，
    //     窗口/容器继续"呼吸"），这与 D43 的收敛语义一致。
    const double mtRaw = in.morphT;
    const double mt = morphHere ? ((mtRaw < 0.0) ? 0.0 : ((mtRaw > 1.5) ? 1.5 : mtRaw)) : 0.0;
    // 单趟形变的两张端点映射（起点：收起包围盒 → 窗口；终点：面板 → 窗口）
    const Map MA = morphHere ? mkMap(in.morphBlockRect) : Map{1.0f, 0.0f, 0.0f};
    const Map MB = morphHere ? mkMap(in.layout.panel) : Map{1.0f, 0.0f, 0.0f};
    const RECT cIcon = in.layout.collapsedIconRect;
    const float tileW = (float)(cIcon.right - cIcon.left);
    const float tileH = (float)(cIcon.bottom - cIcon.top);
    const float micro = tileW / 4.0f, mgap = tileW / 24.0f, mpad = tileW / 12.0f;
    const float mSpan = 3.0f * micro + 2.0f * mgap;
    const int cnt = (in.layout.itemsOnPage > 0) ? in.layout.itemsOnPage : 9;
    // 条目 i 在形变期 t 的**图标方框**（窗口坐标）。容器包络与绘制循环都调它。
    auto itemBoxAt = [&](int i, float* x, float* y, float* sz) {
      const int col = i % 3, row = i / 3;
      const float alx = (float)(cIcon.left - origin.left) + mpad + col * (micro + mgap);
      const float aly = (float)(cIcon.top - origin.top) + (tileH - mSpan) * 0.5f +
                        row * (micro + mgap);
      const float apx = MA.s * alx + MA.ox, apy = MA.s * aly + MA.oy;
      const float asz = micro * MA.s;
      const RECT cell = in.layout.cells[i];
      const float blx = (float)(cell.left - origin.left) + iconOffX;
      const float bly = (float)(cell.top - origin.top) + iconOffY;
      const float bpx = MB.s * blx + MB.ox, bpy = MB.s * bly + MB.oy;
      const float bsz = iconPx * MB.s;
      *x = apx + (bpx - apx) * (float)mt;
      *y = apy + (bpy - apy) * (float)mt;
      *sz = asz + (bsz - asz) * (float)mt;
    };
    // 条目 i 在形变期 t 的**名称方框**（窗口坐标）。与绘制循环共用（单一实现）。
    //   ⚠ 名称也是"内部"，必须一起进容器包络（否则可能探出容器 —— 见 D48）。
    //
    // ---- 2026-10-31 修订（用户两次上报「文字偏移」）----
    //   **修前有两处独立的错**，必须一起改，否则怎么看都"没修"：
    //     ① 静止态名称按**格子**居中（`cellX + 4·scale`，nameW = cellW − 8·scale）
    //        ⇒ 而图标在格内并不居中（横向偏移 = `iconOffX = cellOffsetPx` = 面板边距 M，
    //        它是由**内容块高**推出的纵向居中量）⇒ 名称中心比图标中心**偏左 2.5px**（120dpi）。
    //        这是"平时看着就没对准图标"的那一半 —— 上一轮只动了动画，所以用户说"还没修"。
    //     ② 形变期把名称在"迷你图标中心"与"格中心"之间按 mt 插值
    //        ⇒ 起亮（t≈0.55）之后还会再滑 1.1px → 0.5px。这是"过渡期间在动"的那一半。
    //
    //   ⇒ 现在统一为**一条**几何：名称块的水平中心 == 当前图标框的中心、顶 == 图标底 + 4 DIP。
    //     静止态与形变态用同一个映射（图标框），端点自然重合（D48 的契约不受影响）。
    //     这样图标与名称永远是"一个整体"——图标缩放/平移时名称跟着走，不会相对滑动。
    //
    //   ⚠ 这里**不再引用** `cells[i].left + 4·scale`：那条式子只在"名称按格居中"的口径下成立。
    auto nameBoxAt = [&](int i, float* x, float* y, float* bw, float* bh) {
      const float nameW = cellW - 8.0f * scale;
      const float nameLines = (float)NameLineCapacity((int)cellW, (int)iconPx, scale);
      const float avail = NameAvailHeightPx((int)cellW, (int)iconPx, scale);
      const float need = kNameLineDip * nameLines * scale;
      float shrink = (avail > 0.0f && need > 0.0f) ? (avail / need) : 1.0f;
      if (shrink > 1.0f) shrink = 1.0f;
      if (shrink < 0.55f) shrink = 0.55f;
      float ix = 0.0f, iy = 0.0f, isz = 0.0f;
      itemBoxAt(i, &ix, &iy, &isz);
      *x = ix + isz * 0.5f - nameW * 0.5f;
      *y = iy + isz + 4.0f * scale;
      *bw = nameW;
      *bh = kNameLineDip * nameLines * scale * shrink;
    };
    // 只有**收敛帧**需要撑（未收敛时容器 = 面板铺满窗口，内容按面板映射落在其中，不可能越出）
    if (morphHere && containerConverged && n > 0) {
      float eL = 0.0f, eT = 0.0f, eR = 0.0f, eB = 0.0f;
      // ---- D65（2026-10-22）：名称进包络必须**连续**，不许用 alpha 阈值一刀切 ----
      //   用户上报（本轮原话）：「之前测试的时候会出现缩放过程中阴影过渡不自然，出现跳变现象」。
      //   根因（可判定，见 --test-widget 的「D65 容器尺寸全程连续」）：
      //     旧写法 `nameVisible = (NameAlphaFor(mt) > 0.01f)` 是一个**布尔开关** ——
      //     跨过它那一帧，9 个名称方框**同时**并入包络，容器（连同它的圆角、描边、阴影）
      //     在 1% 的进度里**瞬跳 60px**（实测 p=55%→56%：容器宽 136 → 196）。
      //   修法：把名称框按 alpha **连续地"长"出来** —— alpha=0 时名称框退化成图标框
      //     （对 max 包络毫无贡献），alpha=1 时是完整名称框。中间线性 ⇒ 包络连续 ⇒
      //     容器/圆角/描边/阴影全程连续。
      //   ⚠ 为什么不去掉名称（恒定计入）：那样 p=0⁺ 就把容器撑到"装得下名称"的大小，
      //     中段整段偏胖，且与收起端形状不符。按 alpha 生长既连续、又保住端点。
      //   ⚠ 残留（可接受，登记在此）：alpha 很小时包络略小于名称实际方框，名称理论上
      //     可能探出容器几个像素 —— 但那几帧名称本身几乎透明（alpha<0.15），肉眼不可见。
      const float nameK = NameAlphaFor(mt);
      for (int i = 0; i < cnt && i < 9 && i < n; ++i) {
        float x = 0.0f, y = 0.0f, sz = 0.0f;
        itemBoxAt(i, &x, &y, &sz);
        if (i == 0) { eL = x; eT = y; eR = x + sz; eB = y + sz; }
        else {
          if (x < eL) eL = x;
          if (y < eT) eT = y;
          if (x + sz > eR) eR = x + sz;
          if (y + sz > eB) eB = y + sz;
        }
        if (nameK > 0.001f) {
          float nx = 0.0f, ny = 0.0f, nw = 0.0f, nh = 0.0f;
          nameBoxAt(i, &nx, &ny, &nw, &nh);
          // 从"图标框"连续长成"名称框"：k=0 ⇒ 与图标框重合（不改包络）
          const float nL2 = x + (nx - x) * nameK;
          const float nT2 = y + (ny - y) * nameK;
          const float nR2 = (x + sz) + ((nx + nw) - (x + sz)) * nameK;
          const float nB2 = (y + sz) + ((ny + nh) - (y + sz)) * nameK;
          if (nL2 < eL) eL = nL2;
          if (nT2 < eT) eT = nT2;
          if (nR2 > eR) eR = nR2;
          if (nB2 > eB) eB = nB2;
        }
      }
      if (cnt > 0) {
        // 只扩不缩：容器原本更大时保持原样（端点保真不受影响）
        //   ⚠ D59：这里**不再** floor/ceil —— 包络本身就是小数，取整会让容器在
        //     "被内容撑大"的那几帧上跳 1px（正是本步要消掉的台阶）。
        if (eL < containerRect.left) containerRect.left = eL;
        if (eT < containerRect.top) containerRect.top = eT;
        if (eR > containerRect.right) containerRect.right = eR;
        if (eB > containerRect.bottom) containerRect.bottom = eB;
      }
      // ---- D50：容器**必须夹回视口**（否则左侧/上侧圆角被窗口裁掉 ⇒ 用户看到的"像被裁了一样"）----
      //   容器是在**窗口坐标**里画的：left/top < vl/vt 或 right/bottom > vl+vw 的部分根本不会被
      //   合成，表现为那一边**被切平**（圆角消失）。实测（修复前）：p=56% 时容器左右各越出 10px。
      //   ⇒ 这一步是**兜底**，不是主要修法：主要修法是把名称的终点位置换算到当前窗口
      //     （见 `nameBoxAt`），它从源头消掉了越界；这里再夹一次，保证"任何情况下都不越窗"。
      //   ⚠ D59：夹取边界同步改成**浮点视口**（vl/vt/vw/vh），与 fillXf 同一口径 ——
      //     仍按 0..w 夹会把"视口比位图小 0.5px"的那点边距也当越界，等于把亚像素又抹平。
      if (containerRect.left < vl) containerRect.left = vl;
      if (containerRect.top < vt) containerRect.top = vt;
      if (containerRect.right > vl + vw) containerRect.right = vl + vw;
      if (containerRect.bottom > vt + vh) containerRect.bottom = vt + vh;
    }

    // ================= 面板容器 =================
    // D43：容器收敛时用 **Identity + 已收敛的窗口坐标矩形**画（否则会被 fillXf 重新拉满）
    drawPanelContainer(containerConverged ? D2D1::Matrix3x2F::Identity() : curXf);
    // 内容（条目）改用 contentXf：Fill 时与上面相同；Contain/Cover 时是等比+居中（KI-128）
    rt->SetTransform(hasFill ? contentXf : curXf);

    // ---- KI-128 B：形变期走"单一内容趟"（下面的常规条目循环被跳过）----
    // 逐条目把图标矩形从"微预览位"插值到"面板格位"，并让条目名在后段淡入。
    //   坐标系：直接以**窗口坐标**作图（SetTransform(Identity)），两端点各自先经
    //   "等比 contain"映射到窗口 —— 与 KI-128 的 Contain 同一策略，故全程无形变。
    if (morphHere) {   // morphT>0 = 本趟确实是"形变单趟"（见 Renderer.h）
      // ⚠ D46：`t` / `MA` / `MB` / `cIcon` / `micro,mgap,mpad,mSpan` / `cnt` / `itemBoxAt`
      //   全部已在上面（容器包络那一节）算好并复用 —— **不要再声明一份**：
      //   那会让"容器装得下的内容"与"实际画出的内容"用两套几何，正是要避免的分叉（KI-102 同族）。
      const double t = mt;
      // ---- D34：单趟路径的尺度审计 ----
      //   ⚠ 这一段**必须也审计**：`morphSingleContent` 开启时会在上面**提前 return**，
      //     若不在这里记录，探针读到的是"上一次走两趟路径时的陈旧值" ⇒ p≤10% 那几帧的
      //     读数无意义（实测曾出现 frameScale=31% 而 contentScale=72% 的假告警）。
      //   单趟路径的内容尺度 = 终点映射 MB.s（内容最终要落到面板格位，按面板映射等比）。
      {
        const D2D1_RECT_F pf = ToLocal(in.layout.panel, origin);
        const float pw = pf.right - pf.left;
        const float frameScale = (pw > 0.0f) ? (vw / pw) : 0.0f;
        const float frameAspect = (vh > 0.0f) ? (vw / vh) : 0.0f;
        AuditMorphScale(frameScale, MB.s, frameAspect);
      }
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      (void)tileH; (void)mSpan;
      // ⚠ iconPx / tileDip 复用上面已声明的同名变量（不要再声明一份 —— /W4 会报 C4456 遮蔽）
      // ---- 名称 alpha：**必须由与几何同一个进度驱动**（D41 第一步：时序一致性）----
      //   ⚠⚠ 这里曾经是 `clamp((t − 0.40) / 0.26)` —— 对**同一个 t** 再做一次独立的线性重映射，
      //     于是名称与"图标位置/尺寸"虽然都用 t，却落在**不同的有效时间轴**上：
      //     图标在 t=0.40 时已走完 40%，而名称**才刚刚从 0 开始**。
      //   实测后果（收起逐帧，修正夹具后）：名称消失的那一帧窗口下留白 **24 → 50（+26px）**，
      //     即用户报的"收缩时下方间距大"。
      //   苹果式做法：**所有属性都是同一个进度的函数**，不再"各自重映射"。
      //   ⇒ 现在直接用 `t`（= 形变进度，与图标插值同一个量）：
      //       颜色/透明度用平滑窗（不是硬阈值），使"名称可见性"与几何**同相**变化。
      //   ⚠ 仍保留"后段才出现"的**观感意图**（避免一开始就与飞行中的图标抢注意力），
      //     但实现方式改为**对同一 t 的平滑窗**，且窗口边界与"图标已接近落位"挂钩（t≈0.55）。
      const float nameAlpha = NameAlphaFor((double)t);
      for (int i = 0; i < cnt && i < 9 && i < n; ++i) {
        const RECT cell = in.layout.cells[i];
        // ⚠ D46：几何走**同一个** `itemBoxAt`（容器包络也用它算）——
        //   不要在这里再写一遍插值式，否则"撑容器用的内容"与"画出来的内容"会分叉。
        float x = 0.0f, y = 0.0f, sz = 0.0f;
        itemBoxAt(i, &x, &y, &sz);
        const RenderItem& it = in.items[(size_t)i];
        if (ComPtr<ID2D1Bitmap> bmp = getIcon(it.iconPng)) {
          rt->DrawBitmap(bmp.Get(), RectF(x, y, x + sz, y + sz), it.missing ? 0.42f : 1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
          // B7b-1：兜底块跟随主题（深色档 = 白 0.12，与改动前逐值相同）
          brush->SetColor(paleCol(pale.iconFallback, pale.iconFallback.a));
          rt->FillRoundedRectangle(
              D2D1::RoundedRect(RectF(x, y, x + sz, y + sz), sz * 0.18f, sz * 0.18f), brush.Get());
        }
        // B7b-3：形变期的运行指示点（与静态同口径；图标与名称的几何差由 itemBoxAt 统一给）
        if (it.running && !it.missing) {
          const float rdot = 2.0f * scale;
          brush->SetColor(paleCol(pale.runningDot, pale.runningDot.a));
          rt->FillEllipse(
              D2D1::Ellipse(D2D1::Point2F(x + sz / 2.0f, y + sz + 2.0f * scale), rdot, rdot),
              brush.Get());
        }
        if (nameAlpha > 0.01f && !it.name.empty()) {
          // ⚠ D50：位置与宽高**一律取自 `nameBoxAt`**（容器包络用的是同一个函数）——
          //   绝不能在这里再写一遍（两处各写一遍必然分叉：D48/D50 两次踩的都是这个）。
          float nameX = 0.0f, nameTop = 0.0f, nameW = 0.0f, nameH = 0.0f;
          nameBoxAt(i, &nameX, &nameTop, &nameW, &nameH);
          // 2026-10-31：审计（几何原文，见 Impl::LastItemBox 的说明）
          if (i == 0) {
            auto& b = impl_->lastItem[0];
            b.ok = true; b.ix = x; b.iy = y; b.isz = sz;
            b.nx = nameX; b.ny = nameTop; b.nw = nameW; b.nh = nameH;
          }
          // 同常规路径：形变期的条目名也按格高定行数（方形口径下降为 1 行，不越出格底）
          const int nameLines = NameLineCapacity((int)cellW, (int)iconPx, scale);
          const float nameAvailM = NameAvailHeightPx((int)cellW, (int)iconPx, scale);
          const float nameNeedM = kNameLineDip * (float)nameLines * scale;
          float nameShrinkM = (nameAvailM > 0.0f && nameNeedM > 0.0f) ? (nameAvailM / nameNeedM) : 1.0f;
          if (nameShrinkM > 1.0f) nameShrinkM = 1.0f;
          if (nameShrinkM < 0.55f) nameShrinkM = 0.55f;
          // ---- B7c 热点②：走缓存（键 = 文本 + 格式档 + 宽高 + 行距；见 Impl 里的说明）----
          // ⚠ 缓存返回的是**借用**的裸指针（所有权在缓存），这里**不要**包成 ComPtr：
          //   `ComPtr::Attach` 会接管所有权并在析构时 Release ⇒ 把缓存自己的引用减掉。
          IDWriteTextLayout* lay =
              CachedNameLayout(it.name, 0, nameW, nameH, kNameLineDip * scale * nameShrinkM);
          if (lay) {
            drawContentText(lay, nameX, nameTop, pale.nameText,
                            nameAlpha * (it.missing ? 0.60f : 1.0f));
          }
        }
      }
      // ---- D43：收起端补画**块下方标签**，让形变终点 == 静态收起态 ----
      //   实测差异（p057 vs 收起态）：图标带**已逐值相同**（49x45，列带/行带全同），
      //   唯二差的两项是 ① 容器足迹（上面已按 t 收敛）② 标签（白字 2 vs 125 像素）。
      //   本段补 ②；几何取 collapsedLabelRect（与静态路径同源，不另算）。
      //   ⚠ 不在这段改图标 —— 上一轮误判"图标没收敛"去改它，结果越改越偏。
      {
        const float la = LabelAlphaFor((double)t);
        const RECT& lr = in.layout.collapsedLabelRect;
        if (la > 0.01f && lr.right > lr.left && !in.label.empty()) {
          //  D59：同样补视口偏移（标签与图标/容器同属"画在窗口坐标里"的内容）
          const float lx = (float)(lr.left - origin.left) + vl;
          const float ly = (float)(lr.top - origin.top) + vt;
          const float lw = (float)(lr.right - lr.left);
          const float lh = (float)(lr.bottom - lr.top);
          // ---- B7c 热点②：收起态标签同样走缓存（kind=1，无行距覆盖 ⇒ spacing=0）----
          // 借用缓存里的 layout（不接管所有权，理由同上）
          IDWriteTextLayout* ll = CachedNameLayout(in.label, 1, lw, lh, 0.0f);
          if (ll) {
            // 1px 深色投影 + 白字（与静态收起态同一套画法，保证终点可逐字节比对）
            const float o = 1.0f * scale;
            brush->SetColor(Rgba(0, 0, 0, 0.85f * la));
            rt->DrawTextLayout(D2D1::Point2F(lx - o, ly - o), ll, brush.Get());
            brush->SetColor(Rgba(255, 255, 255, la));
            rt->DrawTextLayout(D2D1::Point2F(lx, ly), ll, brush.Get());
          }
        }
      }
    } else
    for (int i = 0; i < in.layout.itemsOnPage && i < n; ++i) {
      const RECT cell = in.layout.cells[i];
      const float cellX = (float)(cell.left - origin.left);
      const float cellY = (float)(cell.top - origin.top);

      // ---- B7b-2（2026-10-24）：悬停 / 按压反馈 ----
      //   口径取自 UI-v8 §5.1 第 4 行：**不做第二层玻璃**（违反 §4 硬规则 1），
      //   改用"淡填充 + 1px 内描边"表达高光。画在图标之前 ⇒ 天然是条目内容的底。
      //   ⚠ 只画**展开态**（本分支）；收起态块不做条目级反馈（块本身是整体按下/拖动对象）。
      if (i == in.pressIndex || i == in.hoverIndex) {
        const bool pressed = (i == in.pressIndex);
        const theme::Rgba& fill = pressed ? pale.pressFill : pale.hoverFill;
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            RectF(cellX + vl, cellY + vt, cellX + vl + (cell.right - cell.left),
                  cellY + vt + (cell.bottom - cell.top)),
            (float)kTileRadiusDip * scale, (float)kTileRadiusDip * scale);
        brush->SetColor(paleCol(fill, fill.a));
        rt->FillRoundedRectangle(rr, brush.Get());
        if (!pressed) {
          brush->SetColor(paleCol(pale.hoverRim, pale.hoverRim.a));
          rt->DrawRoundedRectangle(rr, brush.Get(), 1.0f);
        }
      }

      const RenderItem& it = in.items[(size_t)i];
      const float ix = cellX + iconOffX;
      const float iy = cellY + iconOffY;
      const float opacity = it.missing ? 0.42f : 1.0f;
      const D2D1_ROUNDED_RECT iconRR = D2D1::RoundedRect(
          RectF(ix, iy, ix + iconPx, iy + iconPx), kIconRadiusDip * scale, kIconRadiusDip * scale);

      // 图标：圆角裁剪（12）+ 1px 内描边；失效条目整体降透明度
      // ⚠ 插值只能用 D2D1_BITMAP_INTERPOLATION_MODE_{NEAREST_NEIGHBOR,LINEAR} ——
      //   `HIGH_QUALITY_CUBIC` 属于 1.1 的 `D2D1_INTERPOLATION_MODE`，只在 ID2D1DeviceContext 上可用
      //   （实测编译失败 C2065 后，直接读 SDK 头 d2d1.h:238-244 确认；本渲染器用的是基础 RenderTarget）
      ComPtr<ID2D1Bitmap> bmp = getIcon(it.iconPng);

      if (bmp) {
        // ⚠⚠ 实测（2026-10-13，视觉回验抓出）：**不要用 PushLayer(geometricMask) 做图标圆角裁剪**。
        //   本渲染器（WIC 位图目标的 ID2D1RenderTarget）上，加了这一层之后 `DrawBitmap`
        //   **零输出**：渲染图里只剩 1px 描边，框内像素与面板底色逐值相同。
        //   证据链：①`--test-render` 的像素断言当时**看不见**这个问题（"颜色数=48" 是被描边
        //   抗锯齿喂饱的，弱断言）；②扫描线实测：cell0 图标框内 x∈[42,82] 与面板背景同值；
        //   ③同一次渲染的**收起态微预览**（同一个 getIcon、**没有 PushLayer**）9 个图标全部正常
        //   —— 单变量对照，确定是层而不是位图。
        //   修法：直接 DrawBitmap，用它的 **opacity 参数**表达失效条目的 .42 淡出（无需层）；
        //   圆角观感由图标自身的 alpha 形状 + 1px 圆角描边承担。
        //   若 B7b 真需要硬裁剪（例如把方形缩略图裁成圆角），改用 ID2D1DeviceContext 的
        //   `CreateRoundedRectangleGeometry` + `PushLayer` 之前，**必须先写一个最小对照实验**。
        rt->DrawBitmap(bmp.Get(), RectF(ix, iy, ix + iconPx, iy + iconPx), opacity,
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        // ---- D47（2026-10-16 用户：「展开后可以不用显示每格的小框」）----
        //   这里原本还画一条**每格 1px 圆角描边**（`DrawRoundedRectangle(iconRR, …, 1.0f)`，
        //   白色 alpha 0.16 / 缺图标 0.07）。用户明确要求去掉 ⇒ 已删除。
        //   ⚠ 只删**展开态**这一处：收起态微预览本来就没有描边（见下方 9 宫格循环），
        //     所以两态的观感现在是一致的（"框"不再出现在任何一态）。
        //   ⚠ `iconRR` 仍保留给"缺图标"分支用（画一块浅色兜底方块，避免静默透明 —— 见下）。
      } else {
        // 没有图标也要**看得见东西**（不许静默画成透明 —— 那会让"缺图标"伪装成"渲染失败"）
        brush->SetColor(paleCol(pale.iconFallback, pale.iconFallback.a));
        rt->FillRoundedRectangle(iconRR, brush.Get());
      }

      // ---- B7b-3（F7 / D19）：运行中指示点 ----
      //   位置：图标**底边中点、圆心距底 1.5 DIP**（直径 4 DIP）⇒ 占 [底−0.5, 底+3.5]。
      //   为什么不按规格的"距图标底 4 DIP"：名称顶就在图标底 +4 DIP
      //   （LayoutEngine::kContentNameGapDip），照抄会正压在名称首行上 ——
      //   第一版就是这么写的，实测 4px 的点被随后绘制的名称盖掉一半（只剩 4 个纯色像素）。
      //   本条同 B7b-2 的圆点：**按真实几何落位，而不是照抄版式假设**。
      //   失效条目不画（灰显优先，避免"已失效但显示在运行"的自相矛盾）。
      if (it.running && !it.missing) {
        const float rdot = 2.0f * scale;
        brush->SetColor(paleCol(pale.runningDot, pale.runningDot.a));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ix + iconPx / 2.0f,
                                                    iy + iconPx + 1.5f * scale),
                                      rdot, rdot),
                        brush.Get());
      }

      // 失效徽标：右上角 15 DIP #ffb020 圆 + 深色 "!"
      if (it.missing) {
        const float br = 7.5f * scale;
        const float bx = ix + iconPx - br;
        const float by = iy + br;
        brush->SetColor(Rgba(0xFF, 0xB0, 0x20, 1.0f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), br, br), brush.Get());
        brush->SetColor(Rgba(0x20, 0x14, 0x00, 1.0f));
        const wchar_t* bang = L"!";
        rt->DrawText(bang, 1, impl_->badgeFormat.Get(),
                     RectF(bx - br, by - br + 1.0f * scale, bx + br, by + br + 1.0f * scale),
                     brush.Get());
      }

      // 名称：11 DIP / 行高 14 / **行数按真实格高定**（D5 的"最多 2 行"仍是上限）+ 末尾截断
      //   ⚠ D32 方形口径：格高被压到 min(95,128)=95 后放不下两行（预算 107 > 95；实测两行名字时
      //     8/9 个格子各溢出约 230 个文字像素到格线以下）⇒ 这里按格高**降为 1 行**（末尾省略号），
      //     名称因此不再越出格底、不压到下一行。非方形口径（格高足够）时仍按 2 行画，行为不变。
      if (!it.name.empty()) {
        const int nameLines = NameLineCapacity((int)cellW, (int)iconPx, scale);
        const float nameTop = iy + iconPx + 4.0f * scale;
        const float nameW = cellW - 8.0f * scale;
        // ---- 2026-10-31：名称水平**居中于图标**（与形变路径 nameBoxAt 同一口径）----
        //   旧式 `cellX + 4·scale` 等价于"居中于**格子**"，而图标在格内并不居中
        //   （横向偏移 = cellOffsetPx = 面板边距 M，由内容块**高**推出）⇒ 静态画面上
        //   名称中心比图标中心**偏左 2.5px**（120dpi 实测）。这就是用户一直看到的"文字偏移"。
        //   ⚠ 必须与 nameBoxAt **同源**（都从 `ix` + 图标尺寸派生），否则 D48 的端点保真会翻。
        const float nameX = ix + (iconPx - nameW) * 0.5f;
        // 2026-10-31：审计（几何原文，见 Impl::LastItemBox 的说明）
        if (i == 0) {
          auto& b = impl_->lastItem[1];
          b.ok = true; b.ix = ix; b.iy = iy; b.isz = iconPx;
          b.nx = nameX; b.ny = nameTop; b.nw = nameW;
          b.nh = kNameLineDip * (float)nameLines * scale;   // 收缩前的名义高（只用于中心 x）
        }
        // ---- D33：名称可用高度不足时**等比收缩**（只缩名称，不动图标）----
        //   格高 85px 时可用仅 12.5px < 一行 17.5px ⇒ 不限缩就会越出格底压到下一行
        //   （探针实测：越界文字像素 328）。收缩下限 0.55 保证仍可读。
        const float nameAvail = NameAvailHeightPx((int)cellW, (int)iconPx, scale);
        const float nameNeed = kNameLineDip * (float)nameLines * scale;
        float nameShrink = (nameAvail > 0.0f && nameNeed > 0.0f) ? (nameAvail / nameNeed) : 1.0f;
        if (nameShrink > 1.0f) nameShrink = 1.0f;
        if (nameShrink < 0.55f) nameShrink = 0.55f;
        IDWriteTextLayout* layout =
            CachedNameLayout(it.name, 0, nameW,
                             kNameLineDip * (float)nameLines * scale * nameShrink,
                             kNameLineDip * scale * nameShrink);
        if (layout) {
          drawContentText(layout, nameX, nameTop, pale.nameText, it.missing ? 0.60f : 1.0f);
        }
      }
    }

    // ---- 2026-10-28（P1-3）：拖入**插入位**指示条 ----
    //   产品一直在算插入位（`FolderWindow::dropIndex_`），但此前**没有任何渲染消费方**
    //   ⇒ 拖文件到面板上看不出"会插到哪"。这里按缝隙编号画一根胶囊：
    //     · index <  count ⇒ 画在第 index 格的**左缘**；
    //     · index == count ⇒ 画在最后一格的**右缘**（"放到最后"）。
    //   只在展开静止态画（形变期 `layout` 是终态、跟当前容器不同步，画了会飘）。
    //   ⚠ 默认 `dropIndex = -1` ⇒ 既有夹具与探针的像素**逐字节不变**。
    if (!in.collapsed && !morphHere && in.dropIndex >= 0 && in.layout.itemsOnPage > 0 &&
        in.dropIndex <= in.layout.itemsOnPage) {
      const int anchor =
          (in.dropIndex < in.layout.itemsOnPage) ? in.dropIndex : (in.layout.itemsOnPage - 1);
      const RECT& c = in.layout.cells[anchor];
      const float gapX = (in.dropIndex < in.layout.itemsOnPage) ? (float)c.left : (float)c.right;
      const float w0 = (std::max)(2.0f, 2.0f * scale);
      const float x = gapX - origin.left + vl;
      const float top = (float)c.top - origin.top + vt;
      const float bottom = (float)c.bottom - origin.top + vt;
      const float inset = (bottom - top) * 0.06f;   // 两端各收 6%：不贴死格边
      const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
          RectF(x - w0 * 0.5f, top + inset, x + w0 * 0.5f, bottom - inset), w0 * 0.5f, w0 * 0.5f);
      brush->SetColor(Rgba(76, 160, 255, 0.95f));
      rt->FillRoundedRectangle(rr, brush.Get());
    }

    // ================= B7b-2：分页圆点 =================
    //   布局层（LayoutEngine::Compute）一直在算 `dotCenters`（UI-v8 §5：直径 6 DIP / 间距 8 /
    //   区域高 18 / bottom 2），但**渲染器从来没画过** ⇒ 满员时用户根本看不出还有第 2 页。
    //   口径：当前页 ×1.15，其余 .32；只在**完全展开的静止态**画 —— 形变期画会跟着目标矩形
    //   浮在缩小的窗口里（那时 layout 是终态，不是当前容器）。
    //   ⚠ 2026-11-30（P1-A）：**必须**加 `!morphHere`。形变单趟把交给 RenderPass 的
    //     `expandProgress` 强制写成 1.0（见 `Render()` 的 `s.expandProgress = 1.0`），
    //     所以这里的 `>= 0.999` 在形变全程恒真 ⇒ 圆点会按**终态面板坐标**、
    //     再叠一层 `(vl, vt)` 视口偏移后画出去（形变期那是双重偏移，正确空间是画布坐标）。
    //     实测（探针把画布外扩到能容纳它）：这些像素落在容器外，靠位图边界**碰巧**被裁掉，
    //     所以当前**看不见** —— 属"死绘制 + 位置空间错"的隐患：画布口径一变（外投影留边距
    //     变大、或容器夹取规则变化）就会浮出来。判据与下面插入位指示条同一口径，顺手清掉。
    if (!morphHere && in.expandProgress >= 0.999 && in.layout.dotsVisible &&
        in.layout.dotCount > 1) {
      const float r0 = (float)in.layout.dotRadiusDip * scale;
      for (int i = 0; i < in.layout.dotCount && i < 20; ++i) {
        const bool active = (i == in.layout.page);
        const float r = r0 * (active ? 1.15f : 1.0f);
        const float cx = (float)(in.layout.dotCenters[i].x - origin.left) + vl;
        const float cy = (float)(in.layout.dotCenters[i].y - origin.top) + vt;
        const theme::Rgba& col = active ? pale.dotActive : pale.dotInactive;
        brush->SetColor(paleCol(col, col.a));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush.Get());
      }
    }

    // ================= 空态 =================
    //   ⚠ 2026-11-30（P1-B）：同样必须加 `!morphHere`。`layout.empty` 是**终态**属性，
    //     形变期恒为真 ⇒ 展开时虚线框 +「空文件夹 / 把桌面上的快捷方式拖进来」两行字
    //     会先按终态面板坐标浮在桌面上，等玻璃长过来再被盖住（空文件夹尤其明显）。
    if (!morphHere && in.layout.empty) {
      // ---- A-1（2026-12-10）：虚线框改为**面板四边内缩 kEmptyDashInsetDip** ----
      //   修前用 UI-v3 的固定 192×92 DIP（`kEmptyDashWDip/H`，已删）：LayoutEngine 把空态
      //   改成 2 列 × 1 行、按 D33 的 68 DIP 方形格计算后没有一方同步 ⇒ 空态面板只有
      //   152×84 DIP，虚线横向溢出 50px、纵向溢出 30px，被画布硬裁；第二行文字像素行
      //   y=78..89 = 面板下缘（零边距）。**10-22 审计的 P1-2 至今未修**。
      //   现在**从面板矩形推导** ⇒ 面板怎么变都不会再溢出（不再有第二处几何真源）。
      const float inset = kEmptyDashInsetDip * scale;
      const float pl = (float)(in.layout.panel.left - origin.left) + vl;
      const float pt = (float)(in.layout.panel.top - origin.top) + vt;
      const float pr = (float)(in.layout.panel.right - origin.left) + vl;
      const float pb = (float)(in.layout.panel.bottom - origin.top) + vt;
      const float dl = pl + inset, dt = pt + inset;
      const float dr = pr - inset, db = pb - inset;
      const float dw = dr - dl, dh = db - dt;
      // 面板比内缩还小时（异常网格）不画：宁可不画，也不要画到面板外被裁一半。
      if (dw > 8.0f * scale && dh > 8.0f * scale) {
        ComPtr<ID2D1StrokeStyle> dashed;
        const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
            D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_DASH, 0.0f);
        impl_->d2d->CreateStrokeStyle(sp, nullptr, 0, dashed.GetAddressOf());
        // 圆角不得大于半边长（内缩后框变小，18 DIP 仍远小于 60/2 = 30，但按实际尺寸夹一次）。
        const float rad = (std::min)((float)kEmptyDashRadiusDip * scale, (std::min)(dw, dh) * 0.5f);
        const D2D1_ROUNDED_RECT dash =
            D2D1::RoundedRect(RectF(dl, dt, dr, db), rad, rad);
        brush->SetColor(paleCol(pale.emptyDash, pale.emptyDash.a));
        if (dashed) rt->DrawRoundedRectangle(dash, brush.Get(), 1.0f, dashed.Get());
        else rt->DrawRoundedRectangle(dash, brush.Get(), 1.0f);

        // ---- 两行文案：**在虚线框内**垂直居中；超宽/超高时按比例缩字号 ----
        //   修前文案按 `dy + 8 / dy + 44 / dy + 80`（DIP）绝对定位 —— 那套偏移是"框高 92"
        //   时代的值，框改小后第二行必然压到面板下缘（实测像素行 y=78..89 = 面板下缘 89）。
        //   现在两条都从**框的实际尺寸**推。
        //   ⚠ 为什么不能继续用 `DrawText`：`emptyFormat` 是 WRAP + 段落居中，框变窄后第二行
        //     （12 个汉字 ≈ 132 DIP）会**折行**，折行又把它顶出框底；而 `DrawText` 的矩形高度
        //     一旦大于文本行高，段落居中还会把字甩到矩形中线外。
        //     ⇒ 先量自然宽/高，再按可用宽高**等比缩字号**（与条目名同一套收缩口径）。
        const wchar_t* l1 = L"空文件夹";
        const wchar_t* l2 = L"把桌面上的快捷方式拖进来";
        const float pad = kEmptyTextPadDip * scale;
        const float availW = dw - 2.0f * pad;
        const float availH = dh - 2.0f * pad;
        const float basePx = kEmptyFontDip * scale;
        if (impl_->dwrite && impl_->emptyFormat && availW > 4.0f && availH > 4.0f) {
          struct Line { const wchar_t* t; UINT32 n; theme::Rgba col; };
          const Line lines[2] = {
              {l1, (UINT32)wcslen(l1), pale.emptyPrimary},
              {l2, (UINT32)wcslen(l2), pale.emptySecondary},
          };
          // ① 量自然尺寸：布局宽给 8192 ⇒ 不折行，量到的就是"要多少才画得完"
          //   （与 MeasureBubble 同一套判据口径；不能一开始就按 availW 建，否则量到的
          //     永远 ≤ availW，"是否超宽"判据恒为假 —— 夹具自己证明自己。）
          float natW = 0.0f, natH = 0.0f;
          for (const Line& ln : lines) {
            ComPtr<IDWriteTextLayout> m;
            if (FAILED(impl_->dwrite->CreateTextLayout(ln.t, ln.n, impl_->emptyFormat.Get(),
                                                       8192.0f, 4096.0f, m.GetAddressOf()))) {
              continue;
            }
            DWRITE_TEXT_METRICS tm{};
            if (FAILED(m->GetMetrics(&tm))) continue;
            natW = (std::max)(natW, tm.width);
            natH += tm.height;
          }
          // ② 收缩比：宽、高各算一次取小者；夹在 [kEmptyTextMinShrink, 1]
          float shrink = 1.0f;
          if (natW > availW && natW > 0.0f) shrink = (std::min)(shrink, availW / natW);
          if (natH > availH && natH > 0.0f) shrink = (std::min)(shrink, availH / natH);
          if (shrink < kEmptyTextMinShrink) shrink = kEmptyTextMinShrink;
          // ③ 按收缩后的字号重建 layout 并绘制。
          //   ⚠ 绘制用的 layout 必须按 **availW** 建（不是 8192）：`emptyFormat` 是
          //     TEXT_ALIGNMENT_CENTER，布局宽 8192 会把字居中到 x≈4096 —— 直接画到画布外。
          //   ⚠ 段落对齐改 NEAR：`emptyFormat` 是 PARAGRAPH_ALIGNMENT_CENTER，布局高给 4096
          //     会把字甩到 y≈2048。行高由 metrics 给出后自己逐行累加，位置完全可控。
          float h1 = 0.0f, h2 = 0.0f;
          ComPtr<IDWriteTextLayout> lay1, lay2;
          for (int i = 0; i < 2; ++i) {
            const Line& ln = lines[i];
            ComPtr<IDWriteTextLayout>& lay = (i == 0) ? lay1 : lay2;
            if (FAILED(impl_->dwrite->CreateTextLayout(ln.t, ln.n, impl_->emptyFormat.Get(),
                                                       availW, 4096.0f, lay.GetAddressOf()))) {
              continue;
            }
            lay->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            if (shrink < 1.0f) {
              const DWRITE_TEXT_RANGE all{0, ln.n};
              lay->SetFontSize(basePx * shrink, all);
            }
            DWRITE_TEXT_METRICS tm{};
            if (FAILED(lay->GetMetrics(&tm))) continue;
            if (i == 0) h1 = tm.height; else h2 = tm.height;
          }
          const float total = h1 + h2;
          float y = dt + (dh - total) * 0.5f;   // 两行整体在框内垂直居中
          for (int i = 0; i < 2; ++i) {
            IDWriteTextLayout* lay = (i == 0) ? lay1.Get() : lay2.Get();
            if (!lay) continue;
            drawContentText(lay, dl + pad, y, lines[i].col, lines[i].col.a);
            y += (i == 0) ? h1 : h2;
          }
        }
      }
    }
  } else {
    // ================= 收起态：圆角块 + 3×3 内容微预览 =================
    // B4j（2026-10-15，用户确认方案 A）：块边长 = 桌面图标格口（不再固定 96 DIP）。
    //   微预览数值按**块宽的比例**缩放（96 DIP 时与 UI-v3 §1 逐值相等）：
    //     微图标 24 = 块/4；间距 4 = 块/24；内边距 8 = 块/12。
    //   这样 96/120/144 任何格口下 3×24+2×4+2×8 = 块宽 的配平关系恒成立。
    const RECT iconRect = in.layout.icon;
    // ---- B4k 修正（用户实测"怎么变圆形了"）----
    //   圆角半径改为**随块宽比例**（块/4）：96 DIP 块时 = 24 DIP（与旧契约逐值一致）；
    //   48 DIP 块时 = 12 DIP。原实现固定 24 DIP，块缩到 48 后半径 = 半边长 → 视觉变圆。
    //   现在无论块多大都是与原来同比例的**圆角方形**。
    const float tileWpx = (float)(iconRect.right - iconRect.left);
    const float collapsedRadius = tileWpx / 4.0f;
    const D2D1_ROUNDED_RECT tile = RoundedLocal(iconRect, origin, collapsedRadius);
    const bool appleTile = (in.glassStyle == RenderInput::GlassStyle::AppleFolder);
    const bool sampleTile = (in.glassStyle == RenderInput::GlassStyle::Sample);
    ComPtr<ID2D1PathGeometry> tilePath;
    if (appleTile && impl_->d2d) {
      tilePath = MakeSquirclePath(impl_->d2d.Get(), tile.rect, collapsedRadius);
    }
    auto fillTile = [&](ID2D1Brush* b) {
      if (tilePath) {
        rt->FillGeometry(tilePath.Get(), b);
      } else {
        rt->FillRoundedRectangle(tile, b);
      }
    };
    auto strokeTile = [&](ID2D1Brush* b, float w) {
      if (tilePath) {
        rt->DrawGeometry(tilePath.Get(), b, w);
      } else {
        rt->DrawRoundedRectangle(tile, b, w);
      }
    };

    // ---- D66（2026-10-22）：收起块改走**同一套玻璃合成** ----
    //   用户实测（截图）：「展开是透明玻璃，收起后整块变成不透明、变黑」。
    //   根因：收起端此前画的是**另一套材质** —— 预热的 blur 背板 + Rgba(16,17,22,.24→.10)
    //   深色渐变 + 0.07 白纱 + 1px 描边 + specular；而面板画的是 ComposeGlass
    //   （透镜/色散/镜面环/贴轮廓内阴影）。两者在 `p≥0.999` 切到静止路径的那一帧**整体互换**
    //   ⇒ 「由透变不透」。这是**端点的材质差**，插值救不了（D65 统一了"框"，没统一"材质"）。
    //   修法：块也走 ComposeGlass，只把 spec 换成**块自己的**矩形与圆角（同一函数、同一令牌）。
    //   ⚠ 熔断：ComposeGlass 失败（分配失败）⇒ `tilePlateDrawn` 保持 false，自然退回下面旧叠层。
    const float tileHpx = (float)(iconRect.bottom - iconRect.top);
    bool tilePlateDrawn = in.noGlassBody;   // G4：同上
    //   ⚠ 不能只在 `in.backdrop.valid()` 时才画：**产品当前不给背板**（D63），
    //     面板走的是 ComposeGlass 的「中性基底 + alpha 让桌面透上来」路径。
    //     若这里要求必须有背板，收起块在生产环境里永远拿不到玻璃 ⇒ 又退回旧叠层（"灰块"）。
    //     ComposeGlass 自己会处理空背板（`hasBg=false` ⇒ 中性基底），所以直接调即可。
    //   ⚠ 形变期（`hasFill`，只有展开方向 p≤0.02 的收起趟会走到）也要画：
    //     否则"静止收起态是玻璃、展开头两帧是旧深色瓦片" ⇒ 由透变黑又出现在**起点**。
    //     画法不同：形变期按当前变换（fillXf 把块映射到窗口）缩放，
    //     静止态按 Identity 1:1 落位（贴图必须与桌面像素对齐）。
    {
      const int tw = (int)std::lround(tileWpx);
      const int th = (int)std::lround(tileHpx);
      if (!in.noGlassBody && tw > 8 && th > 8) {
        const uint32_t stamp = BackdropStamp(in.backdrop);
        const bool sameScreen = impl_->plateTileScreen.left == iconRect.left &&
                                impl_->plateTileScreen.top == iconRect.top &&
                                impl_->plateTileScreen.right == iconRect.right &&
                                impl_->plateTileScreen.bottom == iconRect.bottom;
        const bool contentChanged = (in.backdropSeq != 0)
                                        ? (impl_->plateTileSeq != in.backdropSeq)
                                        : (impl_->plateTileStamp != stamp);
        const bool rebuild = !impl_->plateTileBmp || impl_->plateTileW != tw ||
                             impl_->plateTileH != th ||
                             std::fabs(impl_->plateTileRadius - collapsedRadius) > 0.25f ||
                             std::fabs(impl_->plateTileStrength - in.glassStrength) > 1.0e-4f ||
                             std::fabs(impl_->plateTileBlur - in.backdropBlur) > 1.0e-4f ||
                             std::fabs(impl_->plateTileOpacity - in.glassOpacity) > 1.0e-4f ||
                             std::fabs(impl_->plateTileVeil - in.veilStrength) > 1.0e-4f ||
                             contentChanged || !sameScreen;
        if (rebuild) {
          PlateSpec spec;
          spec.w = tw;
          spec.h = th;
          spec.panelScreen = iconRect;   // 块自己在屏幕上的矩形（采样对齐）
          spec.radiusPx = collapsedRadius;
          spec.scale = scale;
          spec.look = LookForInput(in);
          spec.opacity = in.glassOpacity;
          std::vector<uint8_t> px;
          if (ComposeGlass(in.backdrop, spec, &px)) {
            const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            ComPtr<ID2D1Bitmap> bmp;
            if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)tw, (UINT32)th), px.data(),
                                           (UINT32)tw * 4, props, bmp.GetAddressOf()))) {
              impl_->plateTileBmp = bmp;
              impl_->plateTileW = tw;
              impl_->plateTileH = th;
              impl_->plateTileRadius = collapsedRadius;
              impl_->plateTileStrength = in.glassStrength;
              impl_->plateTileBlur = in.backdropBlur;
              impl_->plateTileOpacity = in.glassOpacity;
              impl_->plateTileVeil = in.veilStrength;
              impl_->plateTileStamp = stamp;
              impl_->plateTileSeq = in.backdropSeq;
              impl_->plateTileScreen = iconRect;
            }
          }
        }
        if (impl_->plateTileBmp) {
          // 贴图自带 squircle 掩码（轮廓外 alpha=0）⇒ 不需要裁剪层
          // ---- D67（2026-10-23）：收起态**不走 fillXf** ----
          //   旧条件只有 `hasFill`，于是收起末段（expanded_ 已是 false ⇒ in.collapsed=true，
          //   但窗口还在生长 ⇒ hasFill=1）会把块贴图按"面板→窗口"的变换画下去：
          //   贴图被压/错位、圆角被窗口裁掉 ⇒ 实测顶边内缩 i1 从 9 掉到 2（方角）。
          //   收起态的正确画法恒等于静止态（1:1 屏幕落位），与窗口是否在生长无关。
          if (hasFill && !in.collapsed) {
            // 形变期：跟随 fillXf（块映射到当前窗口）。缩放量 ≤2%（只在 p≤0.02 出现），
            //   玻璃是中性基底 + 圆角掩码，缩放不会产生"壁纸放大"那类错误。
            rt->DrawBitmap(impl_->plateTileBmp.Get(), tile.rect, 1.0f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
          } else {
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            rt->DrawBitmap(impl_->plateTileBmp.Get(), tile.rect, 1.0f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt->SetTransform(fillXf);
          }
          tilePlateDrawn = true;
        }
      }
    }
    // 收起态也用同一张预热背板（屏幕对齐）：否则小窗是透明块、大窗是模糊玻璃 ⇒ 材质不统一。
    //   只在静止收起态画（形变期由 fillXf 缩放，背板必须保持屏幕锚定，另见 B7a-2 B）。
    //   ⚠ D66：玻璃贴图已经画出来时**跳过**这一层 —— 否则"贴图 + 原背板"叠两次（画面发白）。
    if (!tilePlateDrawn && !hasFill && in.backdrop.valid()) {
      ComPtr<ID2D1RoundedRectangleGeometry> geo;
      ID2D1Geometry* clipGeo = tilePath ? (ID2D1Geometry*)tilePath.Get() : nullptr;
      if (!clipGeo && impl_->d2d &&
          SUCCEEDED(impl_->d2d->CreateRoundedRectangleGeometry(tile, geo.GetAddressOf()))) {
        clipGeo = geo.Get();
      }
      if (clipGeo) {
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        DrawBackdropBitmap(rt, in.backdrop, origin, clipGeo);
        rt->SetTransform(fillXf);
      }
    }
    // ---- 2026-10-22：收起态也走样板的 specular 镜面层（tile 半径 = 块宽/4）----
    if (sampleTile && !tilePlateDrawn) {
      const int tw = (int)std::lround(tile.rect.right - tile.rect.left);
      const int th = (int)std::lround(tile.rect.bottom - tile.rect.top);
      if (tw > 0 && th > 0) {
        if (!impl_->specularTileBmp || impl_->specularTileW != tw ||
            impl_->specularTileH != th ||
            std::fabs(impl_->specularTileRadius - collapsedRadius) > 0.5f) {
          std::vector<uint8_t> buf;
          if (BuildSpecularImage(tw, th, collapsedRadius, &buf)) {
            const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_STRAIGHT));
            ComPtr<ID2D1Bitmap> bmp;
            if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)tw, (UINT32)th), buf.data(),
                                           (UINT32)tw * 4, props, bmp.GetAddressOf()))) {
              impl_->specularTileBmp = bmp;
              impl_->specularTileW = tw;
              impl_->specularTileH = th;
              impl_->specularTileRadius = collapsedRadius;
            }
          }
        }
        if (impl_->specularTileBmp) {
          ComPtr<ID2D1RoundedRectangleGeometry> sgeo;
          if (impl_->d2d &&
              SUCCEEDED(impl_->d2d->CreateRoundedRectangleGeometry(tile, sgeo.GetAddressOf()))) {
            ComPtr<ID2D1Layer> slayer;
            if (SUCCEEDED(rt->CreateLayer(nullptr, slayer.GetAddressOf()))) {
              rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), sgeo.Get()), slayer.Get());
              rt->DrawBitmap(impl_->specularTileBmp.Get(), tile.rect, 0.80f,
                             D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
              rt->PopLayer();
            }
          }
        }
      }
    }
    // 病一（KI-116）：块容器（块∪标签的圆角矩形）与面板容器**矩形不同** ⇒ 放大帧里两条轮廓
    //   同时可见（"双层圆角描边"，6× 放大图可复核）。当时的修法是"形变期收起趟**什么都不画**"。
    // 病二（KI-124 · 复检实测抓出）：**什么都不画**又过头了 —— 面板趟权重为 0 的那一段
    //   （p ∈ (0.02, 0.15)）整帧**没有容器**：实测 edgeMin=0、不透明像素 4431→1611，
    //   到 p=0.20 才弹回 26742 ⇒ 观感"玻璃闪一下没了"。
    // ---- KI-177（D56 · D55 复检整改）：两趟复合与"容器归属"开关**已整体删除** ----
    //   D55 独立复检实测：那两个开关只在两趟路径被读取，而产品恒走单趟路径 ⇒ **不可达**；
    //   唯一走到它的探针段只有"12 张帧落盘"一条断言（见 known-issues §49 KI-177）。
    //   删除后本处恒为"画自己的收起态容器"，与删除前的**产品行为逐字节一致**
    //   （原实现里那个字段在产品路径上恒为默认 false），证据见 D56 的"画面不变"对照。
    // ---- D66：玻璃贴图已画 ⇒ 旧的"深色渐变 + 白纱 + 描边"整体跳过 ----
    //   为什么必须整段跳过（不是"调小一点"）：那三层是"没有玻璃时"的近似材质，
    //   叠在真玻璃上会把它压暗（用户看到的"变黑"正是这层 Rgba(16,17,22,.24) 渐变）。
    if (!tilePlateDrawn) {
      {
        D2D1_GRADIENT_STOP stops[2]{};
        stops[0].position = 0.0f;
        stops[0].color = sampleTile ? Rgba(16, 17, 22, 0.24f) : Rgba(16, 17, 22, 0.30f);
        stops[1].position = 1.0f;
        stops[1].color = sampleTile ? Rgba(16, 17, 22, 0.10f) : Rgba(16, 17, 22, 0.16f);
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, coll.GetAddressOf()))) {
          ComPtr<ID2D1LinearGradientBrush> lg;
          D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp{};
          lp.startPoint = D2D1::Point2F(tile.rect.left, tile.rect.top);
          lp.endPoint = D2D1::Point2F(tile.rect.right, tile.rect.bottom);
          if (SUCCEEDED(rt->CreateLinearGradientBrush(lp, coll.Get(), lg.GetAddressOf()))) {
            fillTile(lg.Get());
          }
        }
      }
      brush->SetColor(Rgba(255, 255, 255, 0.07f));
      fillTile(brush.Get());
      if (appleTile) {
        // 与面板同一条方向性边光（左上亮、右下弱），小窗/大窗材质统一
        D2D1_GRADIENT_STOP rs[3]{};
        rs[0].position = 0.0f;
        rs[0].color = Rgba(255, 255, 255, 0.55f);
        rs[1].position = 0.45f;
        rs[1].color = Rgba(255, 255, 255, 0.20f);
        rs[2].position = 1.0f;
        rs[2].color = Rgba(255, 255, 255, 0.08f);
        ComPtr<ID2D1GradientStopCollection> rc;
        if (SUCCEEDED(rt->CreateGradientStopCollection(rs, 3, rc.GetAddressOf()))) {
          D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES rp{};
          rp.startPoint = D2D1::Point2F(tile.rect.left, tile.rect.top);
          rp.endPoint = D2D1::Point2F(tile.rect.right, tile.rect.bottom);
          ComPtr<ID2D1LinearGradientBrush> rb;
          if (SUCCEEDED(rt->CreateLinearGradientBrush(rp, rc.Get(), rb.GetAddressOf()))) {
            strokeTile(rb.Get(), 1.25f);
          }
        }
      } else {
        brush->SetColor(Rgba(255, 255, 255, 0.34f));
        strokeTile(brush.Get(), 1.0f);
      }
      if (sampleTile) {
        // 样板 tile 的内阴影：顶 .60 / 底 .28（与面板同一组 token）
        D2D1_ROUNDED_RECT inner = tile;
        inner.rect = D2D1::RectF(tile.rect.left + 1.0f, tile.rect.top + 1.0f,
                                 tile.rect.right - 1.0f, tile.rect.bottom - 1.0f);
        inner.radiusX = std::max(0.0f, tile.radiusX - 1.0f);
        inner.radiusY = std::max(0.0f, tile.radiusY - 1.0f);
        D2D1_GRADIENT_STOP hs[2]{};
        hs[0].position = 0.0f;   // 顶
        hs[0].color = Rgba(255, 255, 255, 0.60f);
        hs[1].position = 1.0f;   // 向下 2px 消失
        hs[1].color = Rgba(255, 255, 255, 0.0f);
        ComPtr<ID2D1GradientStopCollection> hc;
        if (SUCCEEDED(rt->CreateGradientStopCollection(hs, 2, hc.GetAddressOf()))) {
          D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES hp{};
          hp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.top);
          hp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.top + 2.0f);
          ComPtr<ID2D1LinearGradientBrush> hb;
          if (SUCCEEDED(rt->CreateLinearGradientBrush(hp, hc.Get(), hb.GetAddressOf()))) {
            rt->DrawRoundedRectangle(inner, hb.Get(), 1.0f);
          }
        }
        D2D1_GRADIENT_STOP bs[2]{};
        bs[0].position = 0.0f;   // 底
        bs[0].color = Rgba(0, 0, 0, 0.28f);
        bs[1].position = 1.0f;
        bs[1].color = Rgba(0, 0, 0, 0.0f);
        ComPtr<ID2D1GradientStopCollection> bc;
        if (SUCCEEDED(rt->CreateGradientStopCollection(bs, 2, bc.GetAddressOf()))) {
          D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES bp{};
          bp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom);
          bp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom - 2.0f);
          ComPtr<ID2D1LinearGradientBrush> bb;
          if (SUCCEEDED(rt->CreateLinearGradientBrush(bp, bc.Get(), bb.GetAddressOf()))) {
            rt->DrawRoundedRectangle(inner, bb.Get(), 1.5f);
          }
        }
      }
    }
    // 审计：收起态容器**实际画下去**的几何（局部 tile 经当前 fillXf 映射到 viewport）
    //   ⚠ 必须**无条件**执行：D66 起"玻璃贴图路径"会跳过上面整段旧叠层，
    //     若把审计也一起跳过，`morphContainerAuditForTest()` 在收起态就恒为 invalid ⇒
    //     探针读到空值（"钩子读不到"会被误当成"容器没画"，KI-102 同族的假信号）。
    {
      const float cx0 = tile.rect.left * fillXf._11 + tile.rect.top * fillXf._21 + fillXf._31;
      const float cy0 = tile.rect.left * fillXf._12 + tile.rect.top * fillXf._22 + fillXf._32;
      const float cx1 = tile.rect.right * fillXf._11 + tile.rect.bottom * fillXf._21 + fillXf._31;
      const float cy1 = tile.rect.right * fillXf._12 + tile.rect.bottom * fillXf._22 + fillXf._32;
      AuditContainer(cx0, cy0, cx1, cy1,
                     collapsedRadius * (fillXf._11 < 0 ? -fillXf._11 : fillXf._11),
                     collapsedRadius * (fillXf._22 < 0 ? -fillXf._22 : fillXf._22));
    }

    // 内容（3×3 微预览 + 标签）用 contentXf：Fill 时 == fillXf（与改动前逐字节一致），
    //   Contain/Cover 时是等比+居中的变换（KI-128）。
    rt->SetTransform(hasFill ? contentXf : fillXf);
    const float tileH = (float)(iconRect.bottom - iconRect.top);
    const float micro = tileWpx / 4.0f;
    const float mgap = tileWpx / 24.0f;
    const float mpad = tileWpx / 12.0f;
    const int n = (int)in.items.size();
    // ---- KI-266（2026-10-30）：0 条目的收起态**必须**有内容 --------------------
    //   实测（桌面实拍 B1-shot-01-collapsed.png）：新建的空文件夹在桌面上是一块**空玻璃**
    //   —— 没有图标、没有九宫格，颜色还随壁纸走（深壁纸=黑块 / 浅壁纸=白块），
    //   用户第一眼认不出这是什么；而"新建文件夹"天然是空的，这是最常见的首次体验。
    //   处置：画 9 个空位，几何与下面的真实微预览**完全同一套**（micro/mgap/mpad），
    //   占位样式也沿用 getIcon 失败时的那个（0.14 白 + 4 DIP 圆角），不新造视觉语言。
    if (n == 0) {
      for (int i = 0; i < 9; ++i) {
        const int col = i % 3, row = i / 3;
        const float mx = (float)(iconRect.left - origin.left) + mpad + col * (micro + mgap);
        const float my = (float)(iconRect.top - origin.top) +
                         (tileH - (3.0f * micro + 2.0f * mgap)) / 2.0f + row * (micro + mgap);
        // 0.22 而不是图标兜底的 0.14：实拍（深色壁纸 + 深色玻璃）下 0.14 几乎看不见
        //   —— 兜底方块上面通常还压着图标/文字，空位则是**唯一的**内容，必须自成形状。
        brush->SetColor(Rgba(255, 255, 255, 0.22f));
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(RectF(mx, my, mx + micro, my + micro), 4.0f * scale, 4.0f * scale),
            brush.Get());
        ++impl_->emptySlotDraws;   // KI-266：接线层证据（本帧真画了几个）
      }
    }
    const int previewCount = n > 9 ? 8 : n;
    const float gridTop = (float)(iconRect.top - origin.top) +
                          (tileH - (3.0f * micro + 2.0f * mgap)) / 2.0f;
    for (int i = 0; i < previewCount; ++i) {
      const int col = i % 3, row = i / 3;
      const float mx = (float)(iconRect.left - origin.left) + mpad + col * (micro + mgap);
      // 纵向居中：格口横纵不等时（本机 95×128），微预览在块内垂直居中而不是顶置
      const float my = gridTop + row * (micro + mgap);
      ComPtr<ID2D1Bitmap> bmp = getIcon(in.items[(size_t)i].iconPng);
      if (bmp) {
        rt->DrawBitmap(bmp.Get(), RectF(mx, my, mx + micro, my + micro), 1.0f,
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
      } else {
        brush->SetColor(Rgba(255, 255, 255, 0.14f));
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(RectF(mx, my, mx + micro, my + micro), 4.0f * scale, 4.0f * scale),
            brush.Get());
      }
    }
    // `9+` 角标（设计-v4 §3：第 10 项起显示；空/少量项不显示）
    if (n > 9) {
      const float offset = 2.0f * (micro + mgap) + micro * 0.5f;
      const float bx = (float)(iconRect.left - origin.left) + mpad + offset;
      const float by = gridTop + offset;
      const float br = 9.0f * scale;
      const float fit = (std::min)(1.0f, micro / (2.0f * br + 1.0f));
      const auto tileTransform = hasFill ? contentXf : fillXf;
      rt->SetTransform(D2D1::Matrix3x2F::Scale(fit, fit, D2D1::Point2F(bx, by)) * tileTransform);
      // ---- D66（2026-10-22）：角标底盘改为**高不透明白** ----
      //   块从"深色瓦片"变成"亮玻璃"之后，原来的 0.34 白盘在亮玻璃上几乎看不见
      //   （--test-render 当场抓到：角标区 109 vs 对照区 101，只差 8 灰阶，正好卡在阈值上）。
      //   设计语言不变（白盘 + 深字），但把底盘加到 0.92、并补一圈极淡暗边 ——
      //   这样在"浅色玻璃"与"深色壁纸"两种底上都有明确边界。
      const D2D1_ELLIPSE badge = D2D1::Ellipse(D2D1::Point2F(bx, by), br, br);
      brush->SetColor(Rgba(255, 255, 255, 0.92f));
      rt->FillEllipse(badge, brush.Get());
      brush->SetColor(Rgba(0, 0, 0, 0.16f));
      rt->DrawEllipse(badge, brush.Get(), 1.0f);
      brush->SetColor(Rgba(0x1C, 0x1C, 0x1E, 1.0f));
      const wchar_t* t = L"9+";
      rt->DrawText(t, 2, impl_->badgeFormat.Get(),
                   RectF(bx - br, by - br + 0.5f * scale, bx + br, by + br + 0.5f * scale),
                   brush.Get());
      rt->SetTransform(tileTransform);
    }

    // ---- B7b-4a（2026-10-28）：收起态的**外投影** ----
    //   必须画在标签**之前**：投影是"盖在外面的暗色"，若画在标签之后会把白色标签字压暗
    //   （实测观感 = 名字发灰）。块下那条标签本来就落在投影环带里，正好借它当背景。
    if (in.shadowMarginPx > 0 && impl_->auditRectValid && !shadowDrawn) {
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      DrawOuterShadow(rt, brush.Get(),
                      RectF(impl_->auditRect[0], impl_->auditRect[1], impl_->auditRect[2],
                            impl_->auditRect[3]),
                      impl_->auditRect[4], impl_->auditRect[5], (float)in.shadowMarginPx);
      shadowDrawn = true;
    }

    // ---- B4k：收起态标签（块下自定义名，观感对齐桌面图标标签）----
    //   白字 + 深色 1px 投影（桌面图标标签 = 白字黑影，深浅壁纸都可读）；
    //   矩形来自 LayoutEngine（labelRect，块下方居中），标签区**不参与命中**（仅显示）。
    if (in.label.empty()) {
      // 无标签：不画（渲染器不负责命中语义，空串 = 关闭标签）
    } else {
      const float lx = (float)(in.layout.labelRect.left - origin.left);
      const float ly = (float)(in.layout.labelRect.top - origin.top);
      const float lw = (float)(in.layout.labelRect.right - in.layout.labelRect.left);
      const float lh = (float)(in.layout.labelRect.bottom - in.layout.labelRect.top);
      // ---- D25：超长名字用**末尾省略号**（用户选定），与面板条目名同一套做法 ----
      //   旧实现直接 DrawText：超长名字会被硬裁（半个字）或溢出矩形。
      //   这里改用 CreateTextLayout + SetTrimming/EllipsisTrimmingSign，
      //   与上方"条目名两行末尾截断（D5）"完全同族，不另发明机制。
      // ---- B7c 热点②：块下标签同样走缓存（kind=1；无行距覆盖 ⇒ spacing=0）----
      // 借用缓存里的 layout（不接管所有权：缓存自己持有，本函数只在本帧读它）
      IDWriteTextLayout* labelLayout = CachedNameLayout(in.label, 1, lw, lh, 0.0f);
      const bool haveLayout = (labelLayout != nullptr);
      // 1px 深色投影（offset 1px×scale）——与桌面标签同思路
      brush->SetColor(Rgba(0, 0, 0, 0.85f));
      const float o = 1.0f * scale;
      if (haveLayout) {
        rt->DrawTextLayout(D2D1::Point2F(lx - o, ly - o), labelLayout, brush.Get());
      } else {
        rt->DrawText(in.label.c_str(), (UINT32)in.label.size(), impl_->labelFormat.Get(),
                     RectF(lx - o, ly - o, lx + lw + o, ly + lh + o), brush.Get());
      }
      // 主字（白，不透明）
      brush->SetColor(Rgba(255, 255, 255, 1.0f));
      if (haveLayout) {
        rt->DrawTextLayout(D2D1::Point2F(lx, ly), labelLayout, brush.Get());
      } else {
        rt->DrawText(in.label.c_str(), (UINT32)in.label.size(), impl_->labelFormat.Get(),
                     RectF(lx, ly, lx + lw, ly + lh), brush.Get());
      }
    }
  }

  // ---- B7b-4a：展开态的外投影（收起态已在标签之前画过，这里跳过）----
  //   位置在内容之后、EndDraw 之前：容器已画完 ⇒ 审计几何一定是本帧真正那一份；
  //   而投影整条落在容器外 ⇒ 不会盖住任何内容。
  if (in.shadowMarginPx > 0 && impl_->auditRectValid && !shadowDrawn) {
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    DrawOuterShadow(rt, brush.Get(),
                    RectF(impl_->auditRect[0], impl_->auditRect[1], impl_->auditRect[2],
                          impl_->auditRect[3]),
                    impl_->auditRect[4], impl_->auditRect[5], (float)in.shadowMarginPx);
    shadowDrawn = true;
  }

  const HRESULT end = rt->EndDraw();
  if (FAILED(end)) {
    // 2026-11-01 修复：D2D 的契约是"EndDraw 失败后 render target 处于未定义状态，必须重建"。
    //   修前只 log + return false，`impl_->rt` 原样保留 ⇒ 后续每帧 BeginDraw/EndDraw 继续失败，
    //   画面永久空白/全黑，而日志只有第一条 —— 现场看起来就是"突然不画了"。
    //   清掉 cachedW/H 让下一帧走 1180 行的重建分支（尺寸不变也会重建）。
    Log::Error(L"Renderer: EndDraw 失败 " + HrText(end) + L" —— 已置空 render target，下一帧重建");
    impl_->rt.Reset();
    impl_->target.Reset();
    impl_->cachedW = 0;
    impl_->cachedH = 0;
    return false;
  }

  // ---- 取回像素 ----
  WICRect lockRect{0, 0, w, h};
  ComPtr<IWICBitmapLock> lock;
  HRESULT hr = target->Lock(&lockRect, WICBitmapLockRead, lock.GetAddressOf());
  if (FAILED(hr)) {
    Log::Error(L"Renderer: WIC Lock 失败 " + HrText(hr));
    return false;
  }
  UINT cb = 0;
  BYTE* data = nullptr;
  hr = lock->GetDataPointer(&cb, &data);
  if (FAILED(hr) || !data) {
    Log::Error(L"Renderer: WIC GetDataPointer 失败 " + HrText(hr));
    return false;
  }
  UINT stride = 0;
  lock->GetStride(&stride);
  // 2026-10-25（P3/MSVC C6385）：按 w*4 逐行拷贝前先确认行距与缓冲足够；
  //   合法 WIC 位图通常 stride==w*4，但这条守卫把“读越界”变成可控失败。
  if (stride < (UINT)w * 4u || (size_t)cb < (size_t)stride * (size_t)h) {
    Log::Error(L"Renderer: WIC 回读缓冲不足（cb=" + std::to_wstring(cb) + L" stride=" +
               std::to_wstring(stride) + L" " + std::to_wstring(w) + L"x" + std::to_wstring(h) + L"）");
    return false;
  }
  surface->w = w;
  surface->h = h;
  surface->bgra.resize((size_t)w * (size_t)h * 4);
  for (int y = 0; y < h; ++y) {
    memcpy(surface->bgra.data() + (size_t)y * (size_t)w * 4, data + (size_t)y * stride,
           (size_t)w * 4);
  }
  // 动画的"透明度 0→1"：整幅 alpha 乘进度（预乘缓冲里 alpha 与 RGB 同乘，保持预乘关系）
  //   放在这里而不是用 D2D 层的理由同 SetTransform：**不用 layer**（KI-075）。
  if (animating && !in.collapsed) {
    const int a = (int)std::lround(prog * 255.0f);
    if (a < 255) {
      // 只缩放 alpha：预乘缓冲里 RGB 已按该 alpha 预乘过，故只需同步缩小 alpha，
      //   视觉上等价于"整幅变淡"，且保持预乘关系（ULW 才能正确合成）
      for (size_t i = 3; i < surface->bgra.size(); i += 4) {
        surface->bgra[i] = (uint8_t)((surface->bgra[i] * a) / 255);
      }
    }
  }
  return true;
}

bool Renderer::SavePng(const std::wstring& path, const RenderSurface& s) {
  if (s.w <= 0 || s.h <= 0 || s.bgra.size() < (size_t)s.w * s.h * 4) return false;
  ComPtr<IWICImagingFactory> wic;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(wic.GetAddressOf())))) {
    return false;
  }
  // 预乘 → 直通：PNG 里存的是**非预乘** BGRA；不换算则半透明处偏暗、看图工具显示错误。
  std::vector<uint8_t> straight((size_t)s.w * s.h * 4);
  for (size_t i = 0; i < (size_t)s.w * s.h; ++i) {
    const uint8_t a = s.bgra[i * 4 + 3];
    for (int c = 0; c < 3; ++c) {
      const uint8_t v = s.bgra[i * 4 + c];
      straight[i * 4 + c] =
          (a == 0) ? 0 : (uint8_t)std::min(255, (int)std::lround(v * 255.0 / a));
    }
    straight[i * 4 + 3] = a;
  }

  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> enc;
  ComPtr<IWICBitmapFrameEncode> frame;
  bool ok = false;
  do {
    if (FAILED(wic->CreateStream(stream.GetAddressOf()))) break;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) break;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.GetAddressOf()))) break;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) break;
    if (FAILED(enc->CreateNewFrame(frame.GetAddressOf(), nullptr))) break;
    if (FAILED(frame->Initialize(nullptr))) break;
    if (FAILED(frame->SetSize((UINT)s.w, (UINT)s.h))) break;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) break;
    if (FAILED(frame->WritePixels((UINT)s.h, (UINT)s.w * 4, (UINT)straight.size(),
                                  straight.data())))
      break;
    if (FAILED(frame->Commit())) break;
    if (FAILED(enc->Commit())) break;
    ok = true;
  } while (false);
  return ok;
}

}  // namespace mf
