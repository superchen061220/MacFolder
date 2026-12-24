#pragma once
#include <span>
#include <string>
#include <vector>
#include "common/Dpi.h"
#include "ui/LayoutEngine.h"

namespace mf {
class FolderWindow;
namespace probe {
class Gate;
struct WidgetSource { const wchar_t* n; const wchar_t* p; };

// One window and report per run. Cases execute in order and share the live window.
struct WidgetCases {
  FolderWindow& widget;
  Gate& gate;
  const std::wstring& dir;
  const UINT dpi;
  const int gridX, gridY;  // injected desktop grid spacing (76 x 102 DIP)
  const int pxStepSq = LayoutEngine::ScaleDip(LayoutEngine::kTileStepDip, dpi);
  const int pxBlock = DipToPx(48, dpi);
  // D24: ScaleDip and DipToPx round differently at 120 DPI. Match the layout engine here.
  const int pxTopPad = LayoutEngine::ScaleDip(LayoutEngine::kCollapsedTopPadDip, dpi);
  // D39: collapsed bounds are square, with the block centered horizontally.
  const int expColW = gridX, expColH = gridX;
  const int expPadX = (gridX - pxBlock) / 2;

  void LayoutAndHitTest();
  void Animation();
  void KeyboardAndPaging();
  void DragAndSnap();
  void DirectionAndRelayout();
  void Snapshots();
  std::vector<long long> GrowthAndViewport();
  void MorphContinuity(const std::vector<long long>& areas);
  void MorphEndpoints();
  void TextAndCollapse(std::span<const WidgetSource> srcs);
  void InteractionAndFeedback();
};
}  // namespace probe
}  // namespace mf
