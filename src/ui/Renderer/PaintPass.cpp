#include "ui/Renderer/PaintPass.h"
#include "ui/Renderer/Drawing.h"

namespace mf {
using namespace drawing;

// 调色板颜色（0–1 分量）→ D2D 颜色；`a` 单独给 = 各调用点的透明度梯度（失效 0.60 / nameAlpha）
D2D1_COLOR_F Renderer::PaintPass::PaletteColor(const theme::Rgba& c, float a) { return RgbaF(c.r, c.g, c.b, a); }

// 名称与空态共用 1 DIP 偏移，投影跟随动效和失效条目的透明度。
void Renderer::PaintPass::DrawContentText(IDWriteTextLayout* layout, float x, float y,
                           const theme::Rgba& ink, float opacity) {
  const float shadow = 0.85f * opacity;
#ifdef MF_WITH_PROBES
  if (!in.omitTextShadowForTest)
#endif
  {
    brush->SetColor(in.contentDark ? Rgba(0, 0, 0, shadow) : Rgba(255, 255, 255, shadow));
    rt->DrawTextLayout(D2D1::Point2F(x - scale, y - scale), layout, brush.Get());
  }
  brush->SetColor(PaletteColor(ink, opacity));
  rt->DrawTextLayout(D2D1::Point2F(x, y), layout, brush.Get());
}

// 图标解码 + 缓存（展开态与收起态**共用**）。
// ⚠ 收起态分支原来**只查缓存、从不解码** → "先画收起态"时微预览永远是空的。
//   首次运行靠**视觉回验**抓到（9 格全是我那条"缺图标"占位块），而像素断言当时看不见它
//   —— 因为"首格图标 ≥2 色"被 1px 描边的抗锯齿喂饱了。
//   逐级 hr 都留日志，避免"图标没画出来"退化成无法定位的沉默。
// KI-289：解码/缓存逻辑抽到 GetIconCached（同一实现，探针预热路径复用它，避免两份分叉）
ComPtr<ID2D1Bitmap> Renderer::PaintPass::GetIcon(const std::wstring& path) {
  return owner.impl_->GetIconCached(rt, scale, path);
}

}  // namespace mf
