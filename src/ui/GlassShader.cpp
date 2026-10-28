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
  if (ex > 0.0f && ey > 0.0f) {
    len = std::pow(std::pow(ex, n) + std::pow(ey, n), 1.0f / n);
  } else {
    len = ex + ey;
  }
  e.dist = r - len;
  // p-范数的解析梯度方向（角部会让法线更偏向"压倒性"的那一轴，正是连续圆角的样子）
  float gx = (ex > 0.0f) ? std::pow(ex, n - 1.0f) : 0.0f;
  float gy = (ey > 0.0f) ? std::pow(ey, n - 1.0f) : 0.0f;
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

// 背板双线性采样（坐标 = 背板像素空间；越界 clamp 到边缘）
inline void SampleBackdrop(const BackdropView& bd, float bx, float by, float out[3]) {
  float x = bx - 0.5f;
  float y = by - 0.5f;
  if (x < 0.0f) x = 0.0f;
  if (y < 0.0f) y = 0.0f;
  const float maxX = (float)(bd.w - 1);
  const float maxY = (float)(bd.h - 1);
  if (x > maxX) x = maxX;
  if (y > maxY) y = maxY;
  const int x0 = (int)x;
  const int y0 = (int)y;
  const int x1 = (x0 + 1 < bd.w) ? x0 + 1 : x0;
  const int y1 = (y0 + 1 < bd.h) ? y0 + 1 : y0;
  const float fx = x - (float)x0;
  const float fy = y - (float)y0;
  const uint8_t* p00 = bd.bgra + (size_t)y0 * (size_t)bd.stride + (size_t)x0 * 4;
  const uint8_t* p10 = bd.bgra + (size_t)y0 * (size_t)bd.stride + (size_t)x1 * 4;
  const uint8_t* p01 = bd.bgra + (size_t)y1 * (size_t)bd.stride + (size_t)x0 * 4;
  const uint8_t* p11 = bd.bgra + (size_t)y1 * (size_t)bd.stride + (size_t)x1 * 4;
  for (int c = 0; c < 3; ++c) {
    const float a = Lerp((float)p00[c], (float)p10[c], fx);
    const float b = Lerp((float)p01[c], (float)p11[c], fx);
    out[c] = Lerp(a, b, fy);
  }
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
  // 法线朝光 ⇒ 亮；背光 ⇒ 只留环境量（玻璃的背光面不是黑的，是"更薄"）
  const float ndl = Clamp01(nx * lx + ny * ly);
  const float dir = sp.ambient + (1.0f - sp.ambient) * std::pow(ndl, 1.6f);
  auto smooth = [](float a, float b, float x) {
    const float t = Clamp01((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
  };
  const float inner = smooth(0.0f, rimW * 0.45f, distanceToEdge);
  const float outer = 1.0f - smooth(rimW * 0.45f, rimW * 1.70f, distanceToEdge);
  const float band = inner * outer;
  // 轮廓最外一丝"接光"：保留，但压低成柔光，不再是 1px 白线
  const float catchEdge = 1.0f - smooth(0.0f, rimW * 0.90f, std::fabs(distanceToEdge));
  const float amp = sp.rimFloor + (sp.rimStrength - sp.rimFloor) * dir;
  return Clamp01(amp * band + 0.08f * catchEdge);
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
  const float disp = spec.look.lens.peakDispDip * spec.scale * std::pow(edgeT, falloff);
  s.outwardX = e.nx * disp;
  s.outwardY = e.ny * disp;
  return s;
}

float RimAlphaAt(const PlateSpec& spec, float nx, float ny, float distanceToEdge) {
  // 2026-10-28（P1-1）：这里保留"算一次 cos/sin"的独立入口（探针/其它调用方用），
  //   但真正的公式只有 `RimAlphaAtDir` 一份；ComposeGlass 走的是**已预计算**的版本。
  return RimAlphaAtDir(spec, nx, ny, distanceToEdge, RimWidthFor(spec),
                       LightCos(spec.look.spec.lightAngleDeg),
                       LightSin(spec.look.spec.lightAngleDeg));
}

bool ComposeGlass(const BackdropView& bd, const PlateSpec& spec, std::vector<uint8_t>* out) {
  if (!spec.valid() || !out) return false;
  const int w = spec.w;
  const int h = spec.h;
  out->assign((size_t)w * (size_t)h * 4, 0);

  const bool hasBg = bd.valid();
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
  const float innerH = std::max(1.0f, look.shadow.innerShadowHeightDip * spec.scale);
  const float glowW = std::max(1.0f, look.spec.innerGlowWidthDip * spec.scale);
  const float bounceH = std::max(1.0f, look.spec.bounceHeightDip * spec.scale);
  // ---- 2026-10-28（P1-1）：整帧常量提到逐像素循环之外 ----
  //   光向 cos/sin 与镜面环带宽 rimW 只依赖 look/scale；原来这两项在每像素上各算一遍
  //   （镜面环一次、内侧柔光又一次）。提出去后逐像素成本只剩乘加。
  const float lightX = LightCos(look.spec.lightAngleDeg);
  const float lightY = LightSin(look.spec.lightAngleDeg);
  const float rimW = RimWidthFor(spec);
  // 内部快路径的判据：这几条"到此为止恒为 0"的边界与下方公式**逐值等价**（见各使用点）
  const float rimCut = rimW * 1.70f;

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
      if (e.dist < band) {
        const float edgeT = Clamp01(1.0f - e.dist / band);
        disp = peak * std::pow(edgeT, falloff);
      }
      float r = 0.0f, g = 0.0f, b = 0.0f;
      if (hasBg) {
        const float sx0 = spec.panelScreen.left + (float)xx / kx + e.nx * disp;
        const float sy0 = spec.panelScreen.top + (float)yy / ky + e.ny * disp;
        const float bx0 = (sx0 - (float)bd.screenRect.left) * bscaleX;
        const float by0 = (sy0 - (float)bd.screenRect.top) * bscaleY;
        float c0[3]{}, c1[3]{}, c2[3]{};
        if (disp > 0.05f && chroma > 0.0f) {
          // 色散：R 走得更远、B 更近（真实玻璃的短波折射率更高，但这里按观感取反）
          const float kR = 1.0f + chroma;
          const float kB = 1.0f - chroma;
          SampleBackdrop(bd, (sx0 + e.nx * disp * (kR - 1.0f) - (float)bd.screenRect.left) * bscaleX,
                         (sy0 + e.ny * disp * (kR - 1.0f) - (float)bd.screenRect.top) * bscaleY, c0);
          SampleBackdrop(bd, bx0, by0, c1);
          SampleBackdrop(bd, (sx0 + e.nx * disp * (kB - 1.0f) - (float)bd.screenRect.left) * bscaleX,
                         (sy0 + e.ny * disp * (kB - 1.0f) - (float)bd.screenRect.top) * bscaleY, c2);
          r = c0[2];
          g = c1[1];
          b = c2[0];
        } else {
          SampleBackdrop(bd, bx0, by0, c1);
          r = c1[2];
          g = c1[1];
          b = c1[0];
        }
      } else {
        // ---- D63（2026-10-22）：无背板 —— 取消背景识别后的主路径 ----
        // 没有背景像素，就**不假装知道背景**：给一个中性基底，靠 alpha 让桌面自己透上来。
        // ⚠ 这里不再做"按明度自适应"：没有像素就没有明度，硬编一个明度等于假装识别。
        r = look.tint.base.r * 255.0f;
        g = look.tint.base.g * 255.0f;
        b = look.tint.base.b * 255.0f;
      }

      // ---- 2. 饱和度 + 提亮 ----
      const float lum = 0.299f * r + 0.587f * g + 0.114f * b;
      r = lum + (r - lum) * look.frost.saturate;
      g = lum + (g - lum) * look.frost.saturate;
      b = lum + (b - lum) * look.frost.saturate;
      r *= look.frost.brightness;
      g *= look.frost.brightness;
      b *= look.frost.brightness;

      // ---- 2.5 背景明度自适应（**仅在真的读到背景时**）----
      //   D63：取消背景识别后 hasBg 恒假，这一段不再执行 —— 没有像素就没有"明度"可言。
      //   注意这不是遗留的死代码：渲染器仍支持背板（探针也在测），只是产品不给。
      //   将来若恢复抓帧，这段的口径见下（暗处抬升、亮处压暗，双向缺一不可）。
      if (hasBg) {
        const float t = Clamp01((lum - 18.0f) / 200.0f);   // 0 = 极暗背景，1 = 很亮
        if (t < 0.45f) {
          const float lift = ((0.45f - t) / 0.45f) * look.frost.darkLiftGain;
          r = Lerp(r, 255.0f, lift);
          g = Lerp(g, 255.0f, lift);
          b = Lerp(b, 255.0f, lift);
        } else {
          const float veil = ((t - 0.45f) / 0.55f) * look.frost.veilGain;
          const float keep = 1.0f - veil;
          r *= keep;
          g *= keep;
          b *= keep;
        }
      }

      // ---- 3. 白纱 + 冷色偏移 ----
      r = Lerp(r, 255.0f, tintA);
      g = Lerp(g, 255.0f, tintA);
      b = Lerp(b, 255.0f, tintA);
      r = Lerp(r, look.tint.cool.r * 255.0f, look.tint.cool.a);
      g = Lerp(g, look.tint.cool.g * 255.0f, look.tint.cool.a);
      b = Lerp(b, look.tint.cool.b * 255.0f, look.tint.cool.a);

      // ---- 4. 内阴影（底缘最重，两侧次之，顶缘几乎为零）----
      {
        float sh = Clamp01(1.0f - e.dist / innerH);
        sh *= sh;
        const float down = Clamp01(e.ny);
        const float darken = look.shadow.innerShadowAlpha * sh * (0.25f + 0.75f * down);
        const float keep = 1.0f - darken;
        r *= keep;
        g *= keep;
        b *= keep;
      }

      // ---- 5. 内侧柔光（宽、极淡、同向）----
      // 2026-10-28（P1-1）：`e.dist >= glowW` 时 gl 恒 0 ⇒ a 恒 0 ⇒ 三个 Lerp 是空操作。
      //   同时改用循环外算好的 lightX/lightY（原来这里每像素一次 cos/sin）。
      if (e.dist < glowW) {
        const float ndl = Clamp01(e.nx * lightX + e.ny * lightY);
        float gl = Clamp01(1.0f - e.dist / glowW);
        gl *= gl;
        const float a = look.spec.innerGlowStrength * gl * ndl;
        r = Lerp(r, 255.0f, a);
        g = Lerp(g, 255.0f, a);
        b = Lerp(b, 255.0f, a);
      }

      // ---- 6. 镜面环 ----
      //   ⚠ D63：真透明（无背板）时镜面环必须**同时抬 alpha**，不能只调颜色 ——
      //     只调颜色会被预乘按 baseAlpha 打折，边缘高光只剩 1–2 个灰阶（门禁实测 98 vs 97）。
      //     物理上也对：玻璃边缘的光学路径更长 ⇒ 更亮也更不透明。
      float rimA = 0.0f;
      {
        // 2026-10-28（P1-1）：`e.dist >= 1.70×rimW` 时 outer 与 catchEdge 都恒为 0
        //   ⇒ 原式结果精确为 0（smooth 在 x>=b 时返回 1）。跳过两次 smoothstep。
        rimA = (e.dist >= rimCut) ? 0.0f
                                  : RimAlphaAtDir(spec, e.nx, e.ny, e.dist, rimW, lightX, lightY);
        if (rimA > 0.0f) {
          r = Lerp(r, 255.0f, rimA);
          g = Lerp(g, 255.0f, rimA);
          b = Lerp(b, 255.0f, rimA);
        }
      }

      // ---- 6.5 菲涅尔（D77，2026-10-25）----
      //   掠射角反射：贴边处趋 1，与光向无关 ⇒ 背光面也有一圈白边（"环"做不到这件事）。
      //   **只推颜色、不推 alpha**：alpha 带宽契约由 --test-render 守着，这一项不参与。
      {
        const float wide = band * look.spec.fresnelWidthRatio;
        if (wide > 0.0f) {
          const float graze = Clamp01(1.0f - e.dist / wide);
          const float fres = look.spec.fresnelStrength * graze * graze * graze;
          if (fres > 0.0f) {
            r = Lerp(r, 255.0f, fres);
            g = Lerp(g, 255.0f, fres);
            b = Lerp(b, 255.0f, fres);
          }
        }
      }

      // ---- 7. 底缘反射（玻璃下方的桌面把光打回来）----
      {
        float bm = Clamp01(1.0f - (float)(h - yy) / bounceH);
        bm *= bm;
        const float down = Clamp01(e.ny);
        const float a = look.spec.bounceStrength * bm * down;
        r = Lerp(r, 255.0f, a);
        g = Lerp(g, 255.0f, a);
        b = Lerp(b, 255.0f, a);
      }

      // ---- 8. 输出（预乘）----
      //   D63：无背板时整体 alpha = tint.baseAlpha（纯 alpha 玻璃的旋钮）；
      //   有背板时 alpha = spec.opacity（D70 起 0.85，见 PlateSpec 注释）。
      //   边缘按镜面强度**额外抬 alpha**（见第 6 步说明），否则透明玻璃的边光会被预乘吃掉。
      //   ⚠ 2026-10-22 试过"中心 alpha 0.07 + 轮廓线/内阴影也当 alpha"（用户要"不要白色底"），
      //     **已回退**：旧断言当场红 3 条。那种观感要靠 GPU 折射撑，不是靠继续削 alpha。
      // D70：有背板时 alpha = spec.opacity（默认 1 = 旧行为；产品传 0.85 留 15% 真透）。
      //   预乘输出下，桌面锐利像素按 (1-a) 从贴图后面补进来，与烘焙的模糊背景同场景 ⇒ 无重影。
      const float a0 = hasBg ? spec.opacity : look.tint.baseAlpha;
      const float a = cov * (a0 + (1.0f - a0) * rimA);
      // 2026-10-25（P2）：双端 clamp。sat>1 时低通道会算成负数（例如黄色 + sat=1.20
      //   的蓝通道约 −11），只钳上界会让 `(uint8_t)(负值)` 变成 UB/回绕。
      r = std::clamp(r, 0.0f, 255.0f);
      g = std::clamp(g, 0.0f, 255.0f);
      b = std::clamp(b, 0.0f, 255.0f);
      uint8_t* px = row + (size_t)xx * 4;
      px[0] = (uint8_t)(b * a + 0.5f);
      px[1] = (uint8_t)(g * a + 0.5f);
      px[2] = (uint8_t)(r * a + 0.5f);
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
