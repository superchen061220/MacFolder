#pragma once
#include "ui/Renderer.h"

namespace mf::probe::render {
int ScaleDipLocal(int dip, UINT dpi);
int CountOpaque(const RenderSurface& s, int x0, int y0, int x1, int y1);
int CountColors(const RenderSurface& s, int x0, int y0, int x1, int y1);
int CountSaturated(const RenderSurface& s, int x0, int y0, int x1, int y1, int minSat);
int CountNearColor(const RenderSurface& s, int x0, int y0, int x1, int y1, int r, int g, int b,
                   int tol);
double MeanLuma(const RenderSurface& s, int x0, int y0, int x1, int y1);
int CountBrighterThan(const RenderSurface& s, int x0, int y0, int x1, int y1, double threshold);
int CountDarkerThan(const RenderSurface& s, int x0, int y0, int x1, int y1, double threshold);
RECT OpaqueBBox(const RenderSurface& s);
bool NearRect(const RECT& got, const RECT& want, int tol);

}  // namespace mf::probe::render
