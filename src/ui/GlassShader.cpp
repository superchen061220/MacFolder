// MacFolder · ui/GlassShader.cpp
// iOS 26 液态玻璃的逐像素合成。纯函数、无 D2D、无全局状态 —— 可在抓帧线程或探针里跑。
//
// 合成顺序（照真实光路的顺序，改顺序会明显不对）：
//   采样(含透镜位移+色散) → 饱和/提亮 → 白纱染色 → 内阴影(压暗) → 内侧柔光(加亮)
//   → 镜面环(加亮) → 底缘反射(加亮) → 乘 squircle 覆盖率 → 预乘
//
// 关键取舍：
//   · **透镜位移向外**：边缘那一圈看到的是"面板外面"的背景，被压进来看起来像玻璃厚度。
//     若向内采样，边缘会显示面板正下方的内容 ⇒ 看起来只是一块模糊，没有玻璃感。
//   · 位移剖面用 `pow(edgeT, falloff)`：贴边最陡、向内快速衰减 ⇒ 窄而锐的折射带（iOS 26），
//     而不是 liquid-gl 那种"宽 bevel"（整个面板都在弯）。
//   · 法线用**矩形核心 + p-范数角部**的解析梯度，不靠 SDF 数值微分：
//     后者每像素要多算 4 次 pow，实测会成为热点，而观感差别看不出来。

#include "ui/GlassShader.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mf {
namespace {

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float Smoothstep(float a, float b, float x) {
  const float t = Clamp01((x - a) / (b - a));
  return t * t * (3.0f - 2.0f * t);
}

// IEC 61966-2-1 精确 sRGB ↔ 线性光查找表（避免逐像素 std::pow，兼顾色彩准确与帧预算）
struct ColorLuts {
  float srgbToLin[256];
  float linToSrgb[4097];

  ColorLuts() {
    for (int i = 0; i < 256; ++i) {
      const float s = (float)i / 255.0f;
      srgbToLin[i] = (s <= 0.04045f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
    }
    for (int i = 0; i <= 4096; ++i) {
      const float l = (float)i / 4096.0f;
      linToSrgb[i] =
          (l <= 0.0031308f) ? (l * 12.92f) : (1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f);
    }
  }
};

const ColorLuts& Luts() {
  static const ColorLuts kLuts;
  return kLuts;
}

inline float SrgbByteToLin(uint8_t v) { return Luts().srgbToLin[v]; }
inline float Srgb01ToLin(float s) {
  const float c = Clamp01(s);
  return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
inline float LinToSrgb01(float l) {
  const float c = Clamp01(l);
  const float pos = c * 4096.0f;
  const int idx = (int)pos;
  const auto& lut = Luts().linToSrgb;
  if (idx >= 4096) return lut[4096];
  return Lerp(lut[idx], lut[idx + 1], pos - (float)idx);
}

// 轮廓几何：到轮廓的距离（内部为正）+ **向外**单位法线
struct Edge {
  float dist = 0.0f;
  float nx = 0.0f;
  float ny = 0.0f;
};

Edge EdgeAt(const PlateSpec& spec, float x, float y) {
  Edge e;
  const float w = (float)spec.w;
  const float h = (float)spec.h;
  float r = spec.radiusPx;
  const float half = (w < h ? w : h) * 0.5f;
  if (r > half) r = half;
  if (r < 0.0f) r = 0.0f;

  // 到"核心矩形"（内缩 r）的有向偏移量，ex/ey 都是非负的向外量
  const float ex = (x < r) ? (r - x) : ((x > w - r) ? (x - (w - r)) : 0.0f);
  const float ey = (y < r) ? (r - y) : ((y > h - r) ? (y - (h - r)) : 0.0f);
  const float sx = (x < r) ? -1.0f : ((x > w - r) ? 1.0f : 0.0f);
  const float sy = (y < r) ? -1.0f : ((y > h - r) ? 1.0f : 0.0f);

  if (ex <= 0.0f && ey <= 0.0f) {
    // 核心矩形内：距离到四条边取最近，法线就是那条边的外法线方向
    const float dl = x - r;
    const float dr = (w - r) - x;
    const float dt = y - r;
    const float db = (h - r) - y;
    float m = dl;
    e.nx = -1.0f;
    e.ny = 0.0f;
    if (dr < m) { m = dr; e.nx = 1.0f; e.ny = 0.0f; }
    if (dt < m) { m = dt; e.nx = 0.0f; e.ny = -1.0f; }
    if (db < m) { m = db; e.nx = 0.0f; e.ny = 1.0f; }
    e.dist = r + m;
    return e;
  }

  const float n = spec.look.geo.squirclePower <= 2.001f ? 2.0f : spec.look.geo.squirclePower;
  float len;
  float gx = 0.0f;
  float gy = 0.0f;
  if (ex > 0.0f && ey > 0.0f) {
    if (std::fabs(n - 4.5f) < 1.0e-3f) {
      // 默认超椭圆 n=4.5：用 sqrt 精确展开 ex^3.5 / ex^4.5，省去角部 4/5 的逐像素 powf
      const float sex = std::sqrt(ex);
      const float sey = std::sqrt(ey);
      gx = ex * ex * ex * sex;
      gy = ey * ey * ey * sey;
      len = std::pow(gx * ex + gy * ey, 1.0f / 4.5f);
    } else {
      gx = std::pow(ex, n - 1.0f);
      gy = std::pow(ey, n - 1.0f);
      len = std::pow(gx * ex + gy * ey, 1.0f / n);
    }
  } else {
    len = ex + ey;
    gx = (ex > 0.0f) ? 1.0f : 0.0f;
    gy = (ey > 0.0f) ? 1.0f : 0.0f;
  }
  e.dist = r - len;
  // p-范数的解析梯度方向（角部会让法线更偏向"压倒性"的那一轴，正是连续圆角的样子）
  gx *= sx;
  gy *= sy;
  const float gl = std::sqrt(gx * gx + gy * gy);
  if (gl > 1.0e-6f) {
    e.nx = gx / gl;
    e.ny = gy / gl;
  } else {
    e.nx = sx;
    e.ny = sy;
  }
  return e;
}

// 通用线性光双线性采样（坐标 = 缓冲区像素空间；越界 clamp 到边缘；避免非线性字节域插值发暗发脏）
inline void SampleBufferLinear(const uint8_t* data, int bw, int bh, int stride,
                               float bx, float by, float outLin[3]) {
  float x = bx - 0.5f;
  float y = by - 0.5f;
  if (x < 0.0f) x = 0.0f;
  if (y < 0.0f) y = 0.0f;
  const float maxX = (float)(bw - 1);
  const float maxY = (float)(bh - 1);
  if (x > maxX) x = maxX;
  if (y > maxY) y = maxY;
  const int x0 = (int)x;
  const int y0 = (int)y;
  const int x1 = (x0 + 1 < bw) ? x0 + 1 : x0;
  const int y1 = (y0 + 1 < bh) ? y0 + 1 : y0;
  const float fx = x - (float)x0;
  const float fy = y - (float)y0;
  const uint8_t* p00 = data + (size_t)y0 * (size_t)stride + (size_t)x0 * 4;
  const uint8_t* p10 = data + (size_t)y0 * (size_t)stride + (size_t)x1 * 4;
  const uint8_t* p01 = data + (size_t)y1 * (size_t)stride + (size_t)x0 * 4;
  const uint8_t* p11 = data + (size_t)y1 * (size_t)stride + (size_t)x1 * 4;
  const float* lut = Luts().srgbToLin;
  for (int c = 0; c < 3; ++c) {
    const float a = Lerp(lut[p00[c]], lut[p10[c]], fx);
    const float b = Lerp(lut[p01[c]], lut[p11[c]], fx);
    outLin[c] = Lerp(a, b, fy);
  }
}

inline void SampleBackdropLinear(const BackdropView& bd, float bx, float by, float outLin[3]) {
  SampleBufferLinear(bd.bgra, bd.w, bd.h, bd.stride, bx, by, outLin);
}

inline float ClampLightShiftDeg(float shiftDeg) {
  return std::clamp(shiftDeg, -28.0f, 28.0f);
}

// 饱满液态弯月面折射剖面：中心严格零位移，圆角具有更饱满厚壁肩峰，贴边呈陡峭水滴唇。
float LensProfile(float t, float falloff, const Edge& edge) {
  if (t <= 0.0f) return 0.0f;
  const float corner4 = 4.0f * edge.nx * edge.nx * edge.ny * edge.ny;
  // 默认 falloff=2.0 时用 t*sqrt(t)*(0.85+0.15*t) 近似 t^1.7，避免逐像素 powf 顶穿 120Hz 帧预算
  const float base = (std::fabs(falloff - 2.0f) < 1.0e-3f)
                         ? (t * std::sqrt(t) * (0.85f + 0.15f * t))
                         : std::pow(t, falloff * 0.85f);
  const float shoulder = 1.15f + 1.65f * corner4;
  const float lip = 0.28f * t * t * t * (1.0f + 0.45f * corner4);
  return base * (1.0f + shoulder * (1.0f - t)) + lip;
}
}  // namespace

// ---- 2026-10-28（P1-1）：把"整帧常量"从逐像素路径里提出来 ----
//   光向的 cos/sin、镜面环带宽 rimW 都只依赖 `look`/`scale`，却被 `RimAlphaAt` 和
//   "内侧柔光"两处**每像素各算一遍**。275² 的面上一段动画就是 ~15 万次三角运算
//   （+ 一个除法和两次 smoothstep 的域计算）。这是纯粹的重复计算，提出来逐值不变。
namespace {
inline float LightCos(float angleDeg) { return std::cos(angleDeg * 3.14159265358979f / 180.0f); }
inline float LightSin(float angleDeg) { return std::sin(angleDeg * 3.14159265358979f / 180.0f); }
inline float RimWidthFor(const PlateSpec& spec) {
  return std::max(1.6f, spec.look.spec.rimDip * spec.scale * 0.95f);
}
// 与 `RimAlphaAt` **同一份**实现（单一实现，避免两处口径分叉）：lx/ly/rimW 由调用方给。
float RimAlphaAtDir(const PlateSpec& spec, float nx, float ny, float distanceToEdge, float rimW,
                    float lx, float ly) {
  const theme::Specular& sp = spec.look.spec;
  // Apple Liquid Glass 斜对角聚光镜面边：左上主光 + 右下对角反光向高曲率圆角聚拢，
  //   非迎光直边轻薄收细，最外缘保留约 1.2px 刀锋级高光亮边。
  const float facing = nx * lx + ny * ly;
  const float ndl = Clamp01(facing);
  const float back = Clamp01(-facing);
  const float corner4 = 4.0f * nx * nx * ny * ny;
  const float pri = (ndl * ndl) * (0.64f + 0.66f * corner4);
  const float sec = (back * back * back) * (0.16f + 0.26f * corner4);
  const float dirGlow = sp.ambient * 0.35f + (1.0f - sp.ambient * 0.35f) * Clamp01(pri + sec);
  const float inner = Smoothstep(0.0f, rimW * 0.35f, distanceToEdge);
  const float outer = 1.0f - Smoothstep(rimW * 0.35f, rimW * 1.25f, distanceToEdge);
  const float band = inner * outer;
  const float knifeEdge = 1.0f - Smoothstep(0.0f, rimW * 0.65f, std::fabs(distanceToEdge));
  const float amp = sp.rimFloor * 0.55f + (sp.rimStrength - sp.rimFloor * 0.55f) * dirGlow;
  const float topBias = (ny < 0.0f) ? 1.0f : 0.62f;
  const float sheen = (0.08f + 0.78f * amp) * (0.52f + 0.48f * topBias * (0.42f + 0.58f * corner4));
  const float knife = knifeEdge * (0.09f + 0.72f * Clamp01(pri * 1.05f + sec * 0.75f));
  return Clamp01(sheen * band + knife);
}
}  // namespace

LensSample SampleLensAt(const PlateSpec& spec, float x, float y) {
  LensSample s;
  if (!spec.valid()) return s;
  const Edge e = EdgeAt(spec, x, y);
  s.distanceToEdge = e.dist;
  s.coverage = Clamp01(e.dist + 0.5f);

  const float band = std::max(1.0f, spec.look.lens.bandDip * spec.scale);
  const float edgeT = Clamp01(1.0f - e.dist / band);
  const float falloff = spec.look.lens.falloff < 0.5f ? 0.5f : spec.look.lens.falloff;
  const float disp = spec.look.lens.peakDispDip * spec.scale * LensProfile(edgeT, falloff, e);
  s.outwardX = e.nx * disp;
  s.outwardY = e.ny * disp;
  return s;
}

float RimAlphaAt(const PlateSpec& spec, float nx, float ny, float distanceToEdge) {
  // 2026-10-28（P1-1）：这里保留"算一次 cos/sin"的独立入口（探针/其它调用方用），
  //   但真正的公式只有 `RimAlphaAtDir` 一份；ComposeGlass 走的是**已预计算**的版本。
  const float effAngle = spec.look.spec.lightAngleDeg + ClampLightShiftDeg(spec.lightShiftDeg);
  return RimAlphaAtDir(spec, nx, ny, distanceToEdge, RimWidthFor(spec),
                       LightCos(effAngle), LightSin(effAngle));
}

bool ComposeGlass(const BackdropView& bd, const PlateSpec& spec, std::vector<uint8_t>* out) {
  if (!spec.valid() || !out) return false;
  const int w = spec.w;
  const int h = spec.h;
  out->assign((size_t)w * (size_t)h * 4, 0);

  const bool hasBg = bd.valid();
  const bool hasSharp = hasBg && bd.hasSharp();
  const float pw = (float)(spec.panelScreen.right - spec.panelScreen.left);
  const float ph = (float)(spec.panelScreen.bottom - spec.panelScreen.top);
  const float kx = (pw > 0.0f) ? (float)w / pw : 1.0f;
  const float ky = (ph > 0.0f) ? (float)h / ph : 1.0f;

  const theme::GlassLook& look = spec.look;
  const float band = std::max(1.0f, look.lens.bandDip * spec.scale);
  const float falloff = look.lens.falloff < 0.5f ? 0.5f : look.lens.falloff;
  const float peak = look.lens.peakDispDip * spec.scale;
  const float chroma = look.lens.chroma;
  const float bdw = (float)(bd.screenRect.right - bd.screenRect.left);
  const float bdh = (float)(bd.screenRect.bottom - bd.screenRect.top);
  const float bscaleX = (bdw > 0.0f) ? (float)bd.w / bdw : 1.0f;
  const float bscaleY = (bdh > 0.0f) ? (float)bd.h / bdh : 1.0f;
  const float sscaleX = (hasSharp && bdw > 0.0f) ? (float)bd.sharpW / bdw : 1.0f;
  const float sscaleY = (hasSharp && bdh > 0.0f) ? (float)bd.sharpH / bdh : 1.0f;
  const float innerH = std::max(1.0f, look.shadow.innerShadowHeightDip * spec.scale);
  const float glowW = std::max(1.0f, look.spec.innerGlowWidthDip * spec.scale);
  const float bounceH = std::max(1.0f, look.spec.bounceHeightDip * spec.scale);
  // ---- 2026-10-28（P1-1）：整帧常量提到逐像素循环之外 ----
  const float lightShift = ClampLightShiftDeg(spec.lightShiftDeg);
  const float effLightAngle = look.spec.lightAngleDeg + lightShift;
  const float lightX = LightCos(effLightAngle);
  const float lightY = LightSin(effLightAngle);
  const float rimW = RimWidthFor(spec);
  // 内部快路径的判据：这几条"到此为止恒为 0"的边界与下方公式**逐值等价**（见各使用点）
  const float rimCut = rimW * 1.70f;
  const float wide = std::max(1.0f, band * look.spec.fresnelWidthRatio);
  const float grooveCut = rimW * 3.45f;
  const float focusCut = rimW * 5.50f;
  const float effectCut = std::max({wide, innerH, glowW, bounceH, rimCut, grooveCut, focusCut});
  const float invWidth = 1.0f / (float)w;
  const float a0 = hasBg ? spec.opacity : look.tint.baseAlpha;
  // 即使 glassOpacity=0，有背板时仍在折射边带保留轻盈实心水滴折射（0.60→0.94），避免边缘玻璃完全消失
  const float bevelSealScale = hasBg ? (0.60f + 0.34f * Clamp01(a0 / 0.35f)) : 0.0f;
  const float baseLinR = hasBg ? 0.0f : Srgb01ToLin(look.tint.base.r);
  const float baseLinG = hasBg ? 0.0f : Srgb01ToLin(look.tint.base.g);
  const float baseLinB = hasBg ? 0.0f : Srgb01ToLin(look.tint.base.b);

  for (int yy = 0; yy < h; ++yy) {
    uint8_t* row = out->data() + (size_t)yy * (size_t)w * 4;
    const float y = (float)yy + 0.5f;
    const float vT = y / (float)h;
    const float tintA = Lerp(look.tint.top.a, look.tint.bottom.a, vT);
    for (int xx = 0; xx < w; ++xx) {
      const float x = (float)xx + 0.5f;
      const Edge e = EdgeAt(spec, x, y);
      // 2026-10-25：轮廓抗锯齿从 1px 线性放宽到 1.5px，圆角不再有台阶。
      const float cov = Clamp01((e.dist + 0.75f) / 1.5f);
      if (cov <= 0.0f) continue;   // 轮廓外：保持全透明

      // ---- 1. 采样（透镜位移 + 色散）----
      // 2026-10-28（P1-1）：`e.dist >= band` 时原式 `Clamp01(1-d/band)` 恒 0 ⇒ `pow(0,f)==0`
      //   ⇒ disp 恒 0。内部像素（squircle 里占绝大多数）整段跳过 div + pow。
      float disp = 0.0f;
      float edgeT = 0.0f;
      const bool inEffect = (e.dist < effectCut);
      const float corner4 = inEffect ? (4.0f * e.nx * e.nx * e.ny * e.ny) : 0.0f;
      if (e.dist < band) {
        edgeT = Clamp01(1.0f - e.dist / band);
        // 液态弯月面折射：贴边陡峭水滴唇 + 饱满圆角肩峰，中心严格保持零位移。
        disp = peak * LensProfile(edgeT, falloff, e);
      }
      float r = 0.0f, g = 0.0f, b = 0.0f;
      if (hasBg) {
        const float sx0 = spec.panelScreen.left + (float)xx / kx + e.nx * disp;
        const float sy0 = spec.panelScreen.top + (float)yy / ky + e.ny * disp;
        const float bx0 = (sx0 - (float)bd.screenRect.left) * bscaleX;
        const float by0 = (sy0 - (float)bd.screenRect.top) * bscaleY;
        const float sharpMix =
            (hasSharp && edgeT > 0.001f) ? (0.86f * edgeT * std::sqrt(edgeT)) : 0.0f;
        float c0[3]{}, c1[3]{}, c2[3]{};
        // 局部色散：集中在陡峭外缘与高曲率圆角；亚像素色散（<0.20px）视觉不可辨，走单次采样省带宽
        const float chromaShift =
            (disp > 0.05f && chroma > 0.0f)
                ? (disp * chroma * (0.45f + 0.90f * edgeT * edgeT + 0.95f * corner4))
                : 0.0f;
        if (chromaShift > 0.20f) {
          const float sxR = sx0 + e.nx * chromaShift;
          const float syR = sy0 + e.ny * chromaShift;
          const float sxB = sx0 - e.nx * chromaShift;
          const float syB = sy0 - e.ny * chromaShift;
          SampleBackdropLinear(bd, (sxR - (float)bd.screenRect.left) * bscaleX,
                               (syR - (float)bd.screenRect.top) * bscaleY, c0);
          SampleBackdropLinear(bd, bx0, by0, c1);
          SampleBackdropLinear(bd, (sxB - (float)bd.screenRect.left) * bscaleX,
                               (syB - (float)bd.screenRect.top) * bscaleY, c2);
          r = c0[2];
          g = c1[1];
          b = c2[0];
          if (sharpMix > 0.001f) {
            float s0[3]{}, s1[3]{}, s2[3]{};
            SampleBufferLinear(bd.sharpBgra, bd.sharpW, bd.sharpH, bd.sharpStride,
                               (sxR - (float)bd.screenRect.left) * sscaleX,
                               (syR - (float)bd.screenRect.top) * sscaleY, s0);
            SampleBufferLinear(bd.sharpBgra, bd.sharpW, bd.sharpH, bd.sharpStride,
                               (sx0 - (float)bd.screenRect.left) * sscaleX,
                               (sy0 - (float)bd.screenRect.top) * sscaleY, s1);
            SampleBufferLinear(bd.sharpBgra, bd.sharpW, bd.sharpH, bd.sharpStride,
                               (sxB - (float)bd.screenRect.left) * sscaleX,
                               (syB - (float)bd.screenRect.top) * sscaleY, s2);
            r = Lerp(r, s0[2], sharpMix);
            g = Lerp(g, s1[1], sharpMix);
            b = Lerp(b, s2[0], sharpMix);
          }
        } else {
          SampleBackdropLinear(bd, bx0, by0, c1);
          r = c1[2];
          g = c1[1];
          b = c1[0];
          if (sharpMix > 0.001f) {
            float s1[3]{};
            SampleBufferLinear(bd.sharpBgra, bd.sharpW, bd.sharpH, bd.sharpStride,
                               (sx0 - (float)bd.screenRect.left) * sscaleX,
                               (sy0 - (float)bd.screenRect.top) * sscaleY, s1);
            r = Lerp(r, s1[2], sharpMix);
            g = Lerp(g, s1[1], sharpMix);
            b = Lerp(b, s1[0], sharpMix);
          }
        }
      } else {
        // ---- D63（2026-10-22）：无背板 —— 预解码的中性基底线性光（循环外已算好，零 pow）----
        r = baseLinR;
        g = baseLinG;
        b = baseLinB;
      }

      // ---- 2. 线性光单次 Rec.709 饱和度提鲜（无二次加工、无高饱和彩度压扁）----
      const float lumLin = 0.2126f * r + 0.7152f * g + 0.0722f * b;
      r = std::max(0.0f, lumLin + (r - lumLin) * look.frost.saturate) * look.frost.brightness;
      g = std::max(0.0f, lumLin + (g - lumLin) * look.frost.saturate) * look.frost.brightness;
      b = std::max(0.0f, lumLin + (b - lumLin) * look.frost.saturate) * look.frost.brightness;

      // ---- 3. 清澈水晶透射（零冷蓝偏色）：中灰真实透出、亮部通透明亮、暗部轻托防塌黑 ----
      if (hasBg) {
        const float sLum = LinToSrgb01(lumLin);
        // 亮部温和滚降（输入 235 → 约 202，兼顾清透与白字描边可读；中灰与暖色几乎无损透出）
        const float veilScale = look.frost.veilGain / 0.18f;
        const float transLin = Clamp01(1.0f - (0.36f * veilScale) * (sLum * sLum));
        // 暗部仅在极暗背景（sLum < 0.28）给中性微光托底，不给中灰和黑发加灰雾
        const float darkWeight = Clamp01(1.0f - sLum * 3.5f);
        const float darkFloorLin = 0.18f * look.frost.darkLiftGain * darkWeight * darkWeight;
        r = r * transLin + darkFloorLin;
        g = g * transLin + darkFloorLin;
        b = b * transLin + darkFloorLin;
      }

      // ---- 4. 弧形水晶表面反光与中性白纱（线性光纯白混合，随 lightShift 微偏扫光）----
      const float u = Clamp01(x * invWidth - lightShift * 0.0045f);
      const float arc = vT + 0.42f * u - 0.22f * u * u;
      const float sky = Clamp01(1.0f - arc * 1.65f);
      const float strip = Clamp01(1.0f - std::fabs(arc - 0.28f) * 6.5f);
      const float pool = Clamp01((vT + 0.48f * u - 0.86f) * 1.65f);
      const float reflection = look.spec.innerGlowStrength *
                               (1.45f * sky * sky + 0.72f * strip * strip + 0.85f * pool * pool);
      // 收薄大面积塑料白雾，保留纯净水晶表面透彻感
      const float veil = Clamp01(0.28f * tintA + 0.07f * reflection);
      r = Lerp(r, 1.0f, veil);
      g = Lerp(g, 1.0f, veil);
      b = Lerp(b, 1.0f, veil);

      // ---- 5~7. 边缘光学（内部像素 e.dist >= effectCut 跳过全部边带公式，守住 120Hz 预算）----
      float rimA = 0.0f;
      if (inEffect) {
        const float d = e.dist / rimW;
        const float facing = e.nx * lightX + e.ny * lightY;
        const float back = Clamp01(-facing);
        const float groove = (d > 0.75f && d < 3.45f)
                                 ? (Smoothstep(0.75f, 1.55f, d) * (1.0f - Smoothstep(1.55f, 3.45f, d)))
                                 : 0.0f;
        const float shadow = Clamp01(1.0f - e.dist / innerH);
        const float grooveWeight = 0.52f + 0.44f * back + 0.24f * corner4;
        const float keep = std::max(
            0.86f,
            1.0f - look.shadow.innerShadowAlpha *
                       (0.52f * groove * grooveWeight + 0.45f * shadow * shadow * (0.14f + 0.46f * back)));
        r *= keep;
        g *= keep;
        b *= keep;

        const float skyEdge = Clamp01(1.0f - e.dist / glowW);
        const float lower = Clamp01(1.0f - (h - y) / bounceH);
        const float focus = Clamp01(1.0f - std::fabs(d - 2.85f) * 0.38f);
        const float graze = Clamp01(1.0f - e.dist / wide);
        const float cornerGain = 1.0f + 0.48f * corner4;
        const float scatter = Clamp01(0.30f * (
            look.spec.fresnelStrength * graze * graze * (0.18f + 0.82f * facing * facing) * cornerGain
            + look.spec.innerGlowStrength * 1.15f * skyEdge * skyEdge * Clamp01(facing) * cornerGain
            + look.spec.bounceStrength *
                  (0.36f * lower * lower + 1.55f * focus * focus * back * back * cornerGain)));
        r = Lerp(r, 1.0f, scatter);
        g = Lerp(g, 1.0f, scatter);
        b = Lerp(b, 1.0f, scatter);

        if (e.dist < rimCut) {
          rimA = RimAlphaAtDir(spec, e.nx, e.ny, e.dist, rimW, lightX, lightY);
          r = Lerp(r, 1.0f, rimA);
          g = Lerp(g, 1.0f, rimA);
          b = Lerp(b, 1.0f, rimA);
        }
      }

      // ---- 8. 线性光 → sRGB 输出（预乘；折射边带密封消重影，面板中心保持 glassOpacity 真透）----
      const float bevelSeal =
          (edgeT > 0.08f && bevelSealScale > 0.0f) ? (Smoothstep(0.08f, 0.78f, edgeT) * bevelSealScale) : 0.0f;
      const float edgeA = std::max(rimA, bevelSeal);
      // Win32 UpdateLayeredWindow(ULW_ALPHA) 中 alpha==0 的像素会被系统直接鼠标穿透：
      // 玻璃轮廓内（cov>=0.5）保底 1/255 命中不透明度（肉眼不可见，但保证 glassOpacity=0 时大窗口仍可拖动/右键）。
      const float hitFloor = (cov >= 0.5f) ? (1.0f / 255.0f) : 0.0f;
      const float a = std::max(hitFloor, cov * (a0 + (1.0f - a0) * edgeA));
      const float sr = LinToSrgb01(r) * 255.0f;
      const float sg = LinToSrgb01(g) * 255.0f;
      const float sb = LinToSrgb01(b) * 255.0f;
      uint8_t* px = row + (size_t)xx * 4;
      px[0] = (uint8_t)(sb * a + 0.5f);
      px[1] = (uint8_t)(sg * a + 0.5f);
      px[2] = (uint8_t)(sr * a + 0.5f);
      px[3] = (uint8_t)(a * 255.0f + 0.5f);
    }
  }
  return true;
}

bool ComposeGlassFallback(const PlateSpec& spec, std::vector<uint8_t>* out) {
  BackdropView none;
  return ComposeGlass(none, spec, out);
}

}  // namespace mf
