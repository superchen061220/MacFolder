#include "probe/ProbeRender/Pixels.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace mf::probe::render {
int ScaleDipLocal(int dip, UINT dpi) { return (int)std::lround(dip * (double)dpi / 96.0); }

int CountOpaque(const RenderSurface& s, int x0, int y0, int x1, int y1) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      if (s.AlphaAt(x, y) > 0) ++n;
  return n;
}

int CountColors(const RenderSurface& s, int x0, int y0, int x1, int y1) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  std::set<unsigned> colors;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (p[3] == 0) continue;
      colors.insert(((unsigned)p[2] << 16) | ((unsigned)p[1] << 8) | p[0]);
    }
  }
  return (int)colors.size();
}

// 饱和像素数（max-min 通道差 ≥ minSat）。
// **为什么必须有这一条**（2026-10-13 实测教训）：初版"图标有真实内容 = 颜色数≥2"被
// **1px 描边的抗锯齿**喂饱 —— 图标整块没画出来时它照样报"颜色数=48"通过。
// 真实应用图标是彩色的（实测源图：regedit 96×96 里 1036/1044 个不透明像素饱和），
// 而缺失图标时那块区域只有面板灰（实测饱和像素 = 0）⇒ 饱和计数是大分离度的判据。
int CountSaturated(const RenderSurface& s, int x0, int y0, int x1, int y1, int minSat) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (p[3] < 32) continue;
      const int mx = std::max((int)p[0], std::max((int)p[1], (int)p[2]));
      const int mn = std::min((int)p[0], std::min((int)p[1], (int)p[2]));
      if (mx - mn >= minSat) ++n;
    }
  }
  return n;
}

// 数"接近某颜色"的不透明像素（用于徽标/角标这类特定色断言）
int CountNearColor(const RenderSurface& s, int x0, int y0, int x1, int y1, int r, int g, int b,
                   int tol) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (p[3] < 200) continue;
      if (abs((int)p[2] - r) <= tol && abs((int)p[1] - g) <= tol && abs((int)p[0] - b) <= tol) ++n;
    }
  }
  return n;
}

// 预乘亮度（0..255）：透明像素贡献 0 —— 这正是"这一层往背景上叠了多少光"的度量。
// 用它做**差分**断言，半透明元素（`9+` 角标 = --glass-line .34、虚线 = .34）才判得准：
// 直接按"白色不透明"去找会一条都找不到（预乘后 0.34 白的通道值只有 ~87）。
double MeanLuma(const RenderSurface& s, int x0, int y0, int x1, int y1) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  if (x1 <= x0 || y1 <= y0) return 0.0;
  double sum = 0.0;
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      sum += 0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2];
      ++n;
    }
  }
  return n ? sum / n : 0.0;
}

// 统计矩形内"比阈值更亮"的像素数（用于虚线这类稀疏笔画）
int CountBrighterThan(const RenderSurface& s, int x0, int y0, int x1, int y1, double threshold) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2] > threshold) ++n;
    }
  }
  return n;
}

// 统计矩形内"比阈值更暗"的像素数（B7b-1：浅色主题的深字必须能被数出来）
int CountDarkerThan(const RenderSurface& s, int x0, int y0, int x1, int y1, double threshold) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2] < threshold) ++n;
    }
  }
  return n;
}

// 不透明像素的外接矩形（本地坐标）。空图返回 {0,0,0,0}
RECT OpaqueBBox(const RenderSurface& s) {
  RECT r{ s.w, s.h, -1, -1 };
  for (int y = 0; y < s.h; ++y) {
    for (int x = 0; x < s.w; ++x) {
      if (s.AlphaAt(x, y) > 0) {
        if (x < r.left) r.left = x;
        if (y < r.top) r.top = y;
        if (x > r.right) r.right = x;
        if (y > r.bottom) r.bottom = y;
      }
    }
  }
  if (r.right < r.left || r.bottom < r.top) return RECT{0, 0, 0, 0};
  r.right += 1; r.bottom += 1;
  return r;
}

bool NearRect(const RECT& got, const RECT& want, int tol) {
  return abs(got.left - want.left) <= tol && abs(got.top - want.top) <= tol &&
         abs(got.right - want.right) <= tol && abs(got.bottom - want.bottom) <= tol;
}

}  // namespace mf::probe::render
