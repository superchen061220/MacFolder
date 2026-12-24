#pragma once
#include <d2d1_1.h>

namespace mf::drawing {
inline D2D1_COLOR_F Rgba(int r, int g, int b, float a) {
  return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}
inline D2D1_COLOR_F RgbaF(float r, float g, float b, float a) { return D2D1::ColorF(r, g, b, a); }
inline D2D1_RECT_F RectF(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }
}  // namespace mf::drawing
