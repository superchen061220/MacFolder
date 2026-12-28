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

// 圆角矩形 SDF：负 = 内部，0 = 边界，正 = 外部（像素）。
inline float RoundedRectSdf(float px, float py, float hw, float hh, float r) {
  const float qx = std::fabs(px) - (hw - r);
  const float qy = std::fabs(py) - (hh - r);
  const float ax = std::max(qx, 0.0f);
  const float ay = std::max(qy, 0.0f);
  return std::sqrt(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.0f) - r;
}

// 两条折射场构建路径（Avenra 剖面 / liquid-gl 平滑带）的公共初始化。
// 2026-10-25 整理：原先这段在 BuildGlassField 与 BuildGlassFieldSmooth 各写一遍，
//   以后加字段只改一处，避免两边悄悄不同步。
void InitGlassField(int w, int h, const RECT& panelLocal, float radiusPx, GlassField* out) {
  out->w = w;
  out->h = h;
  out->panelLeft = panelLocal.left;
  out->panelTop = panelLocal.top;
  out->panelW = panelLocal.right - panelLocal.left;
  out->panelH = panelLocal.bottom - panelLocal.top;
  out->radiusPx = radiusPx;
  out->maxDisp = 0.0f;
  out->dx.assign((size_t)w * (size_t)h, 0.0f);
  out->dy.assign((size_t)w * (size_t)h, 0.0f);
}

// 圆角矩形外法线（SDF 梯度）：两条构建路径原先逐行重复这一段。
inline void RoundedRectNormal(float px, float py, float hw, float hh, float r,
                              float* nx, float* ny) {
  const float qx = std::fabs(px) - (hw - r);
  const float qy = std::fabs(py) - (hh - r);
  const float sx = (px < 0.0f) ? -1.0f : 1.0f;
  const float sy = (py < 0.0f) ? -1.0f : 1.0f;
  *nx = 0.0f;
  *ny = 0.0f;
  if (qx > 0.0f && qy > 0.0f) {
    const float len = std::sqrt(qx * qx + qy * qy);
    if (len > 1e-6f) {
      *nx = sx * qx / len;
      *ny = sy * qy / len;
    }
  } else if (qx > qy) {
    *nx = sx;
  } else {
    *ny = sy;
  }
}

}  // namespace

float BlurSigmaPx(const GlassParams& p) {
  // 2026-10-22：与样板库对齐 —— 它的 `blur` 直接就是 SVG `feGaussianBlur.stdDeviation`（像素），
  //   soft = 0.32px，**不是**旧实现里 ×24 的 7.7px。旧标定把玻璃糊成磨砂卡片，
  //   正是"不像样板"的主因之一；现在保持接近清晰，靠位移与镜面层做透镜感。
  return std::max(0.0f, p.blur) * (float)p.dpi / 96.0f;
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
  // 2026-10-28（P1-6）：中间缓冲改成**线程内复用**，并删掉一个从未被使用的整幅缓冲。
  //   原实现每次 `a(bytes), b(bytes)` 两份全尺寸分配，而 `b` 从头到尾没被写过/读过
  //   —— 1600×1000 的请求区就是白白 malloc/free 6.4MB（30fps ⇒ ~300MB/s 的分配抖动）。
  //   复用后稳态零分配（尺寸不变时 `resize` 不做事）。
  //   ⚠ 只在**同一线程内**复用：本函数会被抓帧线程与 UI 线程分别调用，thread_local 天然隔离；
  //     函数内无递归/嵌套调用。
  thread_local std::vector<uint8_t> scratch;
  if (scratch.size() != bytes) scratch.resize(bytes);
  uint8_t* a = scratch.data();
  const uint8_t* in = src;
  uint8_t* out = dst->data();
  for (int pass = 0; pass < 3; ++pass) {
    BoxPassH(in, a, w, h, stride, r);
    BoxPassV(a, out, w, h, stride, r);
    in = out;
  }
  // 三趟之后 out 已是结果；上面的 in/out 交替保证最后一趟写进 dst。
}

void Saturate(uint8_t* bgra, int w, int h, int stride, float sat) {
  if (!bgra || w <= 0 || h <= 0 || stride / 4 < w || !std::isfinite(sat) || sat == 1.0f) return;
  const auto roundByte = [](float value) -> uint8_t {
    if (value <= 0.0f) return 0;
    if (value >= 255.0f) return 255;
    return static_cast<uint8_t>(std::lround(value));
  };
  for (int y = 0; y < h; ++y) {
    uint8_t* row = bgra + (size_t)y * stride;
    for (int x = 0; x < w; ++x) {
      uint8_t* p = row + x * 4;
      const float b = p[0], g = p[1], r = p[2];
      const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
      p[0] = roundByte(luma + (b - luma) * sat);
      p[1] = roundByte(luma + (g - luma) * sat);
      p[2] = roundByte(luma + (r - luma) * sat);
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

// ============================================================================
// C 段（2026-10-22）：Snell 位移剖面 + 圆角矩形铺开 + 双线性折射
// ============================================================================

float GlassProfile(float t) {
  // Avenra `convexSquircle`：x=0 处竖直切线（玻璃棱），x=1 处平坦（中心）。
  const float x = std::clamp(t, 0.0f, 1.0f);
  const float q = 1.0f - x;
  return std::pow(1.0f - std::pow(q, 4.0f), 0.25f);
}

float Displacement1D(float t, const GlassParams& params) {
  // 1:1 复算 Avenra `compute1D`（128 采样的连续形式）。
  // 2026-10-22 修正：库把位移图归一化到 `128±127` 并令 `feDisplacementMap.scale = maxDisp`，
  //   因此有效位移 = 1D 表原值（**不再乘 0.5**）；旧实现的 0.5 让折射只有样板的一半。
  const float dipScale = (float)params.dpi / 96.0f;
  const float thickness = std::max(0.0f, params.glassThickness) * dipScale;
  const float bezel = std::max(1.0f, params.bezelDip) * dipScale;
  const float n = std::max(1.0001f, params.refractiveIndex);
  const float invN = 1.0f / n;

  const float x = std::clamp(t, 0.0f, 1.0f);
  const float y = GlassProfile(x);
  const float dx = (x < 1.0f) ? 1e-4f : -1e-4f;
  const float d = (GlassProfile(std::clamp(x + dx, 0.0f, 1.0f)) - y) / dx;
  const float m = std::sqrt(d * d + 1.0f);
  const float nx = -d / m;
  const float ny = -1.0f / m;
  const float dt = ny;
  const float k = 1.0f - invN * invN * (1.0f - dt * dt);
  if (k < 0.0f) return 0.0f;
  const float s = invN * dt + std::sqrt(k);
  const float rfx = -s * nx;
  const float rfy = invN - s * ny;
  if (std::fabs(rfy) < 1e-6f) return 0.0f;
  const float lateral = rfx * ((y * bezel + thickness) / rfy);
  return lateral;
}

bool BuildGlassField(int w, int h, const RECT& panelLocal, float radiusPx,
                     const GlassParams& params, GlassField* out) {
  if (!out || w <= 0 || h <= 0) return false;
  const int pw = panelLocal.right - panelLocal.left;
  const int ph = panelLocal.bottom - panelLocal.top;
  if (pw <= 0 || ph <= 0) return false;

  InitGlassField(w, h, panelLocal, radiusPx, out);

  const float dipScale = (float)params.dpi / 96.0f;
  const float bezelPx = std::max(1.0f, params.bezelDip * dipScale);
  const float hw = (float)pw * 0.5f;
  const float hh = (float)ph * 0.5f;
  const float r = std::clamp(radiusPx, 0.0f, std::min(hw, hh));

  // 1D 表（129 项，线性插值）：位移只与“到边缘的深度 t”有关。
  float table[129]{};
  for (int i = 0; i <= 128; ++i) table[i] = Displacement1D((float)i / 128.0f, params);

  const float cx = (float)panelLocal.left + hw;
  const float cy = (float)panelLocal.top + hh;
  float maxDisp = 0.0f;

  for (int y = 0; y < h; ++y) {
    const float py = ((float)y + 0.5f) - cy;
    const size_t row = (size_t)y * (size_t)w;
    for (int x = 0; x < w; ++x) {
      const float px = ((float)x + 0.5f) - cx;
      const float d = RoundedRectSdf(px, py, hw, hh, r);
      if (d >= 0.0f) continue;                     // 面板外：恒等
      const float inset = -d;
      if (inset >= bezelPx) continue;              // 折射带外：恒等
      const float t = std::clamp(inset / bezelPx, 0.0f, 1.0f);
      const float ft = t * 128.0f;
      const int i0 = std::min(127, (int)ft);
      const float frac = ft - (float)i0;
      const float mag = table[i0] * (1.0f - frac) + table[i0 + 1] * frac;
      if (mag == 0.0f) continue;

      float nx = 0.0f, ny = 0.0f;
      RoundedRectNormal(px, py, hw, hh, r, &nx, &ny);
      const float dx = -nx * mag;                  // 向内 = 放大（凸面）
      const float dy = -ny * mag;
      out->dx[row + (size_t)x] = dx;
      out->dy[row + (size_t)x] = dy;
      maxDisp = std::max(maxDisp, std::max(std::fabs(dx), std::fabs(dy)));
    }
  }
  out->maxDisp = maxDisp;
  return true;
}

bool BuildGlassFieldSmooth(int w, int h, const RECT& panelLocal, float radiusPx, GlassField* out) {
  // 逐行对应的 GLSL 见 third_party/liquid-gl/PROVENANCE.md §「产品端用了什么」。
  if (!out || w <= 0 || h <= 0) return false;
  const int pw = panelLocal.right - panelLocal.left;
  const int ph = panelLocal.bottom - panelLocal.top;
  if (pw <= 0 || ph <= 0) return false;

  InitGlassField(w, h, panelLocal, radiusPx, out);

  const float hw = (float)pw * 0.5f, hh = (float)ph * 0.5f;
  const float r = std::clamp(radiusPx, 0.0f, std::min(hw, hh));
  const float minDim = (float)std::min(pw, ph);
  const float bevelPx = 0.15f * minDim;     // liquid-gl 默认 bevelWidth
  const float refrPx = 0.01f * minDim;      // 默认 refraction
  const float depthPx = 0.08f * minDim;     // 默认 bevelDepth
  const float cx = (float)panelLocal.left + hw;
  const float cy = (float)panelLocal.top + hh;
  auto smoothstep = [](float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / std::max(1e-6f, e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
  };

  float maxDisp = 0.0f;
  for (int y = 0; y < h; ++y) {
    const float py = ((float)y + 0.5f) - cy;
    const size_t row = (size_t)y * (size_t)w;
    for (int x = 0; x < w; ++x) {
      const float px = ((float)x + 0.5f) - cx;
      const float d = RoundedRectSdf(px, py, hw, hh, r);
      if (d >= 0.0f) continue;
      const float inset = -d;
      const float edge = 1.0f - smoothstep(0.0f, bevelPx, inset);
      if (edge <= 0.0f) continue;

      float nx = 0.0f, ny = 0.0f;
      RoundedRectNormal(px, py, hw, hh, r, &nx, &ny);

      const float lenN = std::sqrt(px * px + py * py) / minDim;
      const float centreBlend = smoothstep(0.15f, 0.45f, lenN);
      const float mag =
          (edge * refrPx + std::pow(edge, 10.0f) * depthPx) * centreBlend;
      const float dx = -nx * mag;   // 向内采样（凸面放大）
      const float dy = -ny * mag;
      out->dx[row + (size_t)x] = dx;
      out->dy[row + (size_t)x] = dy;
      maxDisp = std::max(maxDisp, std::max(std::fabs(dx), std::fabs(dy)));
    }
  }
  out->maxDisp = maxDisp;
  return true;
}

void ApplyRefraction(const uint8_t* src, int w, int h, int stride, const GlassField& field,
                     float chroma, std::vector<uint8_t>* dst) {
  if (!src || !dst || w <= 0 || h <= 0 || stride < w * 4 || !field.valid() || field.w != w ||
      field.h != h) {
    return;
  }
  const size_t bytes = (size_t)stride * (size_t)h;
  dst->assign(bytes, 0);
  const float c = std::clamp(chroma, -0.5f, 0.5f);
  // 通道顺序按 BGRA：B 位移最小、G 不变、R 位移最大（与 liquid-glass-js 的
  // `scale_R=2s(1+c) / scale_G=2s / scale_B=2s(1−c)` 同号）。
  const float perChannel[3] = {1.0f - c, 1.0f, 1.0f + c};

  const int xmax = w - 1;
  const int ymax = h - 1;

  for (int y = 0; y < h; ++y) {
    const uint8_t* srow = src + (size_t)y * stride;
    uint8_t* drow = dst->data() + (size_t)y * stride;
    for (int x = 0; x < w; ++x) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      const float fx = field.dx[i];
      const float fy = field.dy[i];
      uint8_t* o = drow + (size_t)x * 4;
      if (fx == 0.0f && fy == 0.0f) {
        std::memcpy(o, srow + (size_t)x * 4, 4);
        continue;
      }
      for (int ch = 0; ch < 3; ++ch) {
        const float mul = perChannel[ch];
        float sx = (float)x + fx * mul;
        float sy = (float)y + fy * mul;
        sx = std::clamp(sx, 0.0f, (float)xmax);
        sy = std::clamp(sy, 0.0f, (float)ymax);
        const int x0 = (int)sx;
        const int y0 = (int)sy;
        const int x1 = std::min(x0 + 1, xmax);
        const int y1 = std::min(y0 + 1, ymax);
        const float ax = sx - (float)x0;
        const float ay = sy - (float)y0;
        const uint8_t* p00 = src + (size_t)y0 * stride + (size_t)x0 * 4;
        const uint8_t* p10 = src + (size_t)y0 * stride + (size_t)x1 * 4;
        const uint8_t* p01 = src + (size_t)y1 * stride + (size_t)x0 * 4;
        const uint8_t* p11 = src + (size_t)y1 * stride + (size_t)x1 * 4;
        const float top = (float)p00[ch] * (1.0f - ax) + (float)p10[ch] * ax;
        const float bot = (float)p01[ch] * (1.0f - ax) + (float)p11[ch] * ax;
        const float v = top * (1.0f - ay) + bot * ay;
        o[ch] = ClampByte((int)(v + 0.5f));
      }
      o[3] = 255;
    }
  }
}

bool PrepareGlassBackdrop(const uint8_t* src, int w, int h, int stride, const GlassField& field,
                          const GlassParams& params, std::vector<uint8_t>* dst) {
  if (!field.valid() || field.w != w || field.h != h) {
    return PrepareBackdrop(src, w, h, stride, params, dst);
  }
  const int radius = (int)std::lround(BlurSigmaPx(params));
  std::vector<uint8_t> blurred;
  BlurBox3(src, w, h, stride, radius, &blurred);
  if (blurred.empty()) return false;
  std::vector<uint8_t> refracted;
  ApplyRefraction(blurred.data(), w, h, stride, field, params.chroma, &refracted);
  if (refracted.empty()) return false;
  Saturate(refracted.data(), w, h, stride, params.saturation);
  *dst = std::move(refracted);
  return true;
}

// 2026-10-22：移植样板 `@avenra/liquid-glass` 1.2.0（MIT，© DevSam7t3）的 `computeSpecular`。
//   逐行对照 `liquid-glass.esm.js`；只把 ImageData 换成 BGRA8、RGB 保持库里的灰度 c。
bool BuildSpecularImage(int w, int h, float radiusPx, std::vector<uint8_t>* out) {
  if (!out || w <= 0 || h <= 0) return false;
  out->assign((size_t)w * (size_t)h * 4, 0);
  const float sVecX = std::cos(3.14159265358979f / 3.0f);
  const float sVecY = std::sin(3.14159265358979f / 3.0f);
  const float r = std::clamp(radiusPx, 0.0f, (float)std::min(w, h) * 0.5f);
  const float rSq = r * r;
  const float rp1 = r + 1.0f;
  const float rp1Sq = rp1 * rp1;
  const float rmSSq = std::max(0.0f, (r - 1.5f) * (r - 1.5f));
  const float wB = (float)w - 2.0f * r;
  const float hB = (float)h - 2.0f * r;

  for (int y1 = 0; y1 < h; ++y1) {
    for (int x1 = 0; x1 < w; ++x1) {
      const float x = (x1 < r) ? (float)x1 - r : ((x1 >= w - r) ? (float)x1 - r - wB : 0.0f);
      const float y = (y1 < r) ? (float)y1 - r : ((y1 >= h - r) ? (float)y1 - r - hB : 0.0f);
      const float dSq = x * x + y * y;
      if (dSq > rp1Sq || dSq < rmSSq) continue;
      const float dist = std::sqrt(dSq);
      const float op = (dSq < rSq) ? 1.0f : (1.0f - (dist - r) / (rp1 - r));
      const float nx = (dist > 0.0f) ? x / dist : 0.0f;
      const float ny = (dist > 0.0f) ? y / dist : 0.0f;
      const float dp = std::fabs(nx * sVecX + (-ny) * sVecY);
      const float t = std::clamp((r - dist) / 1.5f, 0.0f, 1.0f);
      const float cf = dp * std::sqrt(std::max(0.0f, 1.0f - (1.0f - t) * (1.0f - t)));
      const float c = std::min(255.0f, 255.0f * cf);
      const float a = std::min(255.0f, c * cf * op);
      uint8_t* q = out->data() + ((size_t)y1 * (size_t)w + (size_t)x1) * 4;
      q[0] = q[1] = q[2] = (uint8_t)(c + 0.5f);
      q[3] = (uint8_t)(a + 0.5f);
    }
  }
  return true;
}

GlassParams GlassParamsForStrength(double strength) {
  GlassParams p;
  const float s = std::clamp((float)strength, 0.0f, 1.0f);
  // 2026-10-22：与样板 PRESETS 对齐 —— soft = n 1.42 / bezel 14，
  //   strong = n 1.78 / bezel 26。**glassStrength=0 现在就是 soft**（不再等于关掉折射）。
  p.refractiveIndex = 1.42f + 0.36f * s;
  p.bezelDip = 14.0f + 12.0f * s;
  return p;
}

}  // namespace mf
