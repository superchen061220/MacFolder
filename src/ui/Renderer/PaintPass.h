#pragma once
#include "ui/Renderer/Impl.h"
#include "ui/Theme.h"

namespace mf {
// Borrows the active D2D target and brush until EndDraw. No state survives a frame.
struct Renderer::PaintPass {
  Renderer& owner;
  const RenderInput& in;
  ID2D1RenderTarget* rt;
  ComPtr<ID2D1SolidColorBrush>& brush;
  const RECT& origin;
  float scale;
  float vl, vt, vw, vh;
  bool hasFill;
  const D2D1::Matrix3x2F& fillXf;
  const D2D1::Matrix3x2F& contentXf;
  const theme::Content& pale;

  bool shadowDrawn = false;  // Collapsed preview draws its shadow before the label.
  void DrawExpanded();
  void DrawCollapsed();

  // The expanded item bounds may enlarge the panel before it is painted.
  D2D1_RECT_F containerRect{};
  float radiusDipFinal = 0;
  bool containerConverged = false;

 private:
  void PreparePanel();
  void DrawPanelContainer(const D2D1::Matrix3x2F& xf);
  static D2D1_COLOR_F PaletteColor(const theme::Rgba& c, float a);
  static float SmoothStep(float edge0, float edge1, float x);
  void DrawContentText(IDWriteTextLayout* layout, float x, float y,
                       const theme::Rgba& ink, float opacity);
  bool ComputeNormalizedIconSrcRect(const std::wstring& iconPng, ID2D1Bitmap* bmp,
                                    float blend, D2D1_RECT_F* outSrc);
  void DrawOverflowBadge(float cx, float cy, float micro, float alpha);
  void DrawCollapsedPreviewContent(const RECT& tileRect, float alpha, bool countEmptySlots);
  ComPtr<ID2D1Bitmap> GetIcon(const std::wstring& path);
};
}  // namespace mf
