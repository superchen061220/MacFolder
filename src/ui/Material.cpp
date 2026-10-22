#include "ui/Material.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mf {
namespace {

inline uint8_t ClampByte(int v) {
  if (v < 0) return 0;
  if (v > 255) return 255;
  return (uint8_t)v;
}

// 单趟水平/垂直 box blur（滑动窗口，clamp 边界）。
void BoxPassH(const uint8_t* src, uint8_t* dst, int w, int h, int stride, int r) {
  const int win = 2 * r + 1;
  const uint32_t rec = (uint32_t)((1u << 16) / (uint32_t)win);   // 倒数乘法：整数除法 3.4M 次 ≈ 10ms（实测）
  for (int y = 0; y < h; ++y) {
    const uint8_t* row = src + (size_t)y * stride;
    uint8_t* out = dst + (size_t)y * stride;
    int sum[4] = {0, 0, 0, 0};
    for (int i = -r; i <= r; ++i) {
      const int x = std::clamp(i, 0, w - 1);
      for (int c = 0; c < 4; ++c) sum[c] += row[x * 4 + c];
    }
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 4; ++c) {
        // +32768 = 四舍五入：纯截断会让"均匀 128"变成 127（实测）
        out[x * 4 + c] = (uint8_t)((((uint32_t)sum[c] * rec) + 32768u) >> 16);
      }
      const int xa = std::clamp(x - r, 0, w - 1);
      const int xb = std::clamp(x + r + 1, 0, w - 1);
      for (int c = 0; c < 4; ++c) {
        sum[c] += row[xb * 4 + c] - row[xa * 4 + c];
      }
    }
  }
}

void BoxPassV(const uint8_t* src, uint8_t* dst, int w, int h, int stride, int r) {
  const int win = 2 * r + 1;
  const uint32_t rec = (uint32_t)((1u << 16) / (uint32_t)win);
  std::vector<int> sum((size_t)w * 4, 0);
  for (int yy = -r; yy <= r; ++yy) {
    const int y = std::clamp(yy, 0, h - 1);
    const uint8_t* row = src + (size_t)y * stride;
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 4; ++c) sum[(size_t)x * 4 + c] += row[x * 4 + c];
    }
  }
  for (int y = 0; y < h; ++y) {
    uint8_t* out = dst + (size_t)y * stride;
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 4; ++c) {
        out[x * 4 + c] = (uint8_t)((((uint32_t)sum[(size_t)x * 4 + c] * rec) + 32768u) >> 16);
      }
    }
    const int ya = std::clamp(y - r, 0, h - 1);
    const int yb = std::clamp(y + r + 1, 0, h - 1);
    const uint8_t* ra = src + (size_t)ya * stride;
    const uint8_t* rb = src + (size_t)yb * stride;
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 4; ++c) {
        sum[(size_t)x * 4 + c] += rb[x * 4 + c] - ra[x * 4 + c];
      }
    }
  }
}

}  // namespace

float BlurSigmaPx(const GlassParams& p) {
  // ⚠ 这是**初版标定**，不是库内公式（UI-v8 §2.3 已标【推断】）。
  //   soft：blur=0.32 → σ≈7.7px @96dpi。C 段会用对照图再校。
  return std::max(0.0f, p.blur) * 24.0f * (float)p.dpi / 96.0f;
}

void BlurBox3(const uint8_t* src, int w, int h, int stride, int radius,
              std::vector<uint8_t>* dst) {
  if (!src || !dst || w <= 0 || h <= 0 || stride < w * 4) return;
  const size_t bytes = (size_t)stride * (size_t)h;
  dst->assign(bytes, 0);
  if (radius <= 0) {
    std::memcpy(dst->data(), src, bytes);
    return;
  }
  const int r = std::min({radius, std::max(1, w / 2), std::max(1, h / 2)});
  std::vector<uint8_t> a(bytes), b(bytes);
  const uint8_t* in = src;
  uint8_t* out = dst->data();
  for (int pass = 0; pass < 3; ++pass) {
    BoxPassH(in, a.data(), w, h, stride, r);
    BoxPassV(a.data(), out, w, h, stride, r);
    in = out;
  }
  // 三趟之后 out 已是结果；上面的 in/out 交替保证最后一趟写进 dst。
}

void Saturate(uint8_t* bgra, int w, int h, int stride, float sat) {
  if (!bgra || sat == 1.0f) return;
  for (int y = 0; y < h; ++y) {
    uint8_t* row = bgra + (size_t)y * stride;
    for (int x = 0; x < w; ++x) {
      uint8_t* p = row + x * 4;
      const float b = p[0], g = p[1], r = p[2];
      const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
      p[0] = ClampByte((int)(luma + (b - luma) * sat + 0.5f));
      p[1] = ClampByte((int)(luma + (g - luma) * sat + 0.5f));
      p[2] = ClampByte((int)(luma + (r - luma) * sat + 0.5f));
      // alpha 不动（抓帧恒 255）
    }
  }
}

bool PrepareBackdrop(const uint8_t* src, int w, int h, int stride, const GlassParams& params,
                     std::vector<uint8_t>* dst) {
  if (!src || !dst || w <= 0 || h <= 0 || stride < w * 4) return false;
  const int radius = (int)std::lround(BlurSigmaPx(params));
  BlurBox3(src, w, h, stride, radius, dst);
  if (dst->empty()) return false;
  Saturate(dst->data(), w, h, stride, params.saturation);
  return true;
}

float RoundedRectEdgeDistance(float x, float y, float w, float h, float radius) {
  const float hx = w * 0.5f, hy = h * 0.5f;
  const float r = std::min({radius, hx, hy});
  const float qx = std::fabs(x - hx) - (hx - r);
  const float qy = std::fabs(y - hy) - (hy - r);
  const float ax = std::max(qx, 0.0f), ay = std::max(qy, 0.0f);
  const float outside = std::sqrt(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.0f) - r;
  return -outside;   // 正 = 在内部，单位 px（到边缘的近似距离）
}

}  // namespace mf
