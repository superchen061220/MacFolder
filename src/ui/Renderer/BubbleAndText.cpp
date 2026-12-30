#include "ui/Renderer/Impl.h"
#include "common/Log.h"
#include "common/Util.h"
#include "ui/Renderer/Geometry.h"

namespace mf {
using namespace drawing;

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
  const D2D1_RECT_F bodyRect = RectF(0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f);
  const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(bodyRect, r, r);

  // 2026-12-29：升级为苹果原生半透明磨砂玻璃质感（保持中心 α ≥ 212 兼顾可读性与通透感）
  auto makeGradBrush = [&](const D2D1_GRADIENT_STOP* stops, UINT32 count,
                           D2D1_POINT_2F p0, D2D1_POINT_2F p1) -> ComPtr<ID2D1LinearGradientBrush> {
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(rt->CreateGradientStopCollection(stops, count, coll.GetAddressOf())) || !coll) {
      return nullptr;
    }
    ComPtr<ID2D1LinearGradientBrush> gb;
    if (FAILED(rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(p0, p1),
                                             coll.Get(), gb.GetAddressOf()))) {
      return nullptr;
    }
    return gb;
  };

  // 1) 主体柔和垂直磨砂渐变
  const D2D1_GRADIENT_STOP bodyStops[2] = {
      {0.0f, in.dark ? Rgba(40, 44, 56, 0.88f) : Rgba(252, 253, 255, 0.90f)},
      {1.0f, in.dark ? Rgba(24, 27, 36, 0.84f) : Rgba(238, 243, 250, 0.86f)},
  };
  ComPtr<ID2D1LinearGradientBrush> bodyGrad = makeGradBrush(
      bodyStops, 2, D2D1::Point2F(0.0f, bodyRect.top), D2D1::Point2F(0.0f, bodyRect.bottom));
  if (bodyGrad) {
    rt->FillRoundedRectangle(rr, bodyGrad.Get());
  } else {
    brush->SetColor(in.dark ? Rgba(30, 33, 42, 0.86f) : Rgba(246, 249, 253, 0.88f));
    rt->FillRoundedRectangle(rr, brush.Get());
  }

  // 2) 顶部柔和玻璃镜面光泽带（前 42% 高度平滑淡出，增强液态玻璃立体感）
  const D2D1_GRADIENT_STOP sheenStops[2] = {
      {0.0f, in.dark ? Rgba(255, 255, 255, 0.12f) : Rgba(255, 255, 255, 0.28f)},
      {1.0f, Rgba(255, 255, 255, 0.0f)},
  };
  const float sheenBottom = bodyRect.top + (bodyRect.bottom - bodyRect.top) * 0.45f;
  ComPtr<ID2D1LinearGradientBrush> sheenGrad = makeGradBrush(
      sheenStops, 2, D2D1::Point2F(0.0f, bodyRect.top), D2D1::Point2F(0.0f, sheenBottom));
  if (sheenGrad) {
    const D2D1_ROUNDED_RECT innerRR =
        D2D1::RoundedRect(RectF(1.0f, 1.0f, (float)w - 1.0f, (float)h - 1.0f),
                          std::max(1.0f, r - 0.5f), std::max(1.0f, r - 0.5f));
    rt->FillRoundedRectangle(innerRR, sheenGrad.Get());
  }

  // 3) 1px 方向性镜面亮边（左上迎光更亮，右下柔和收敛）
  const D2D1_GRADIENT_STOP rimStops[2] = {
      {0.0f, in.dark ? Rgba(255, 255, 255, 0.44f) : Rgba(255, 255, 255, 0.90f)},
      {1.0f, in.dark ? Rgba(255, 255, 255, 0.12f) : Rgba(15, 20, 32, 0.14f)},
  };
  ComPtr<ID2D1LinearGradientBrush> rimGrad = makeGradBrush(
      rimStops, 2, D2D1::Point2F(bodyRect.left, bodyRect.top),
      D2D1::Point2F(bodyRect.right, bodyRect.bottom));
  if (rimGrad) {
    rt->DrawRoundedRectangle(rr, rimGrad.Get(), 1.0f);
  } else {
    brush->SetColor(in.dark ? Rgba(255, 255, 255, 0.24f) : Rgba(0, 0, 0, 0.12f));
    rt->DrawRoundedRectangle(rr, brush.Get(), 1.0f);
  }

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

}  // namespace mf
