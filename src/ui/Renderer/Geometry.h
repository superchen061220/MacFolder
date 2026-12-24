#pragma once
#include "ui/Renderer.h"
#include "ui/Theme.h"
#include <d2d1_1.h>
#include <wrl/client.h>

namespace mf::drawing {
theme::GlassLook LookForInput(const RenderInput& in);
D2D1_RECT_F ToLocal(const RECT& r, const RECT& origin);
D2D1_RECT_F ToLocalF(const D2D1_RECT_F& r, const RECT& origin);
D2D1_ROUNDED_RECT RoundedLocal(const RECT& r, const RECT& origin, float radius);
uint32_t BackdropStamp(const BackdropInput& bd);
bool DrawBackdropBitmap(ID2D1RenderTarget* rt, const BackdropInput& bd, const RECT& origin,
                        ID2D1Geometry* clip);
Microsoft::WRL::ComPtr<ID2D1PathGeometry> MakeSquirclePath(ID2D1Factory* factory, const D2D1_RECT_F& r,
                                           float radius);
bool IsCollapseOvershoot(const RenderInput& in);
void DrawOuterShadow(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                     const D2D1_RECT_F& base, float rx, float ry, float margin);

inline D2D1_COLOR_F Rgba(int r, int g, int b, float a) {
  return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}
inline D2D1_COLOR_F RgbaF(float r, float g, float b, float a) { return D2D1::ColorF(r, g, b, a); }
inline D2D1_RECT_F RectF(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }
}  // namespace mf::drawing
