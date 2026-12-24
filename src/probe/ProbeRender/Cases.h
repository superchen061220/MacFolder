#pragma once
#include "probe/ProbeGate.h"
#include "ui/Renderer.h"
#include <vector>

namespace mf::probe::render {
struct IconPick {
  std::wstring name;
  std::wstring png;
  bool missing = false;
};

// Cases share the renderer caches and fixture icons in their original order.
struct Cases {
  Gate& gate;
  Renderer& renderer;
  const std::wstring& dir;
  const std::vector<IconPick>& icons;
  const RECT anchor;

  void StateMatrix(bool injectBreak);
  void Subpixel();
  void Theme();
  void GlassControls();
  void PagingAndHover();
  void Backdrop();
  void Refraction();
  void Bubbles(const std::wstring& outDir);
  void Shadow(const std::wstring& outDir);
};

}  // namespace mf::probe::render
