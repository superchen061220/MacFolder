// MacFolder · ui/Theme.cpp
// 令牌的换算与几何辅助。**不含绘制、不含 D2D 调用** —— 纯数值，可在任何线程/探针里跑。

#include "ui/Theme.h"

#include <cmath>

namespace mf {
namespace theme {

namespace {
float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
}  // namespace

void GlassLook::ApplyStrength(float s01) {
  const float s = Clamp01(s01);
  // 0 不是"关掉折射"（D62 起产品语义如此）：最薄的一档仍然看得出玻璃边。
  //   ⚠ 这四条**会覆盖** Lens/Frost 结构体的默认值 —— 改默认值时两处都要改，
  //     否则改了个寂寞（首轮就是这样：默认值改了、被这里盖回去，出图一点没变）。
  lens.bandDip = 20.0f + s * 10.0f;      // 0.5 → 25.0 DIP（液态厚边弯月折射带）
  lens.peakDispDip = 13.5f + s * 7.5f;   // 0.5 → 17.25 DIP（立体水滴边缘弯折）
  // 晶莹液态玻璃棱镜色散：配合着色器角部聚焦权重，直边干净、圆角清透闪光
  lens.chroma = 0.042f + s * 0.056f;     // 0.5 → 0.070
  // 折射越强，中心越"通透"一点（强透镜把注意力吸到边缘，中间压太多会脏）
  frost.blurSigmaDip = 0.80f - s * 0.40f;   // 0.5 → 0.6 DIP
}

GlassLook LookForStrength(float s01) {
  GlassLook look = DefaultLook();
  look.ApplyStrength(s01);
  return look;
}

GlassLook DefaultLook() {
  GlassLook look;
  // 默认折射强度 0.5（与 settings.glassStrength 默认一致）
  look.ApplyStrength(0.5f);
  return look;
}

// ---- D67：背景模糊的换算（**唯一一处**把 0–1 变成 σ）----
//   平方而不是线性：低端（0–0.3）必须给足分辨率 —— 用户在这个区间调的是"要不要一点点磨砂"，
//   线性映射会让前 30% 的行程全挤在 1px 以内，感觉滑块没用。
//   上限 12 DIP：再大背景就只剩色块，玻璃里"什么都认不出来"，与"要透明"相反。
Frost FrostForBlur(float b01) {
  const float b = Clamp01(b01);
  Frost f;
  f.blurSigmaDip = 10.5f * b * b;
  // 饱和（线性光空间单次提鲜，不再在背板与着色器重复饱和）：
  //   b=0 → 1.00（原图不失真），默认 b=0.6 → 1.11，b=1.0 → 1.18（通透液态保鲜）。
  f.saturate = 1.00f + 0.18f * b;
  f.brightness = 1.00f;
  return f;
}

// ---- B7b-1（2026-10-24）：内容调色板（**唯一换算点**）----
//   深色（现有形态）：白字 —— 玻璃在暗背景上会抬亮，白字是第一可读选择。
//   浅色：近黑字（0.09/0.09/0.11，不是纯黑）—— 纯黑在明亮玻璃上边缘发硬，
//     与 iOS 的"深灰标签"也不符；alpha 梯度沿用深色档的同一组值，便于门禁用同一判据对比。
//   ⚠ 深浅两档的**色相必须中性偏冷**（b 略高于 r），否则在暖壁纸上会显脏。
Content ContentFor(bool dark) {
  Content c;
  if (dark) return c;  // 结构体默认值就是深色档（白字），不重复写一遍数字
  c.nameText = MakeRgba(0.09f, 0.09f, 0.11f, 1.0f);
  c.iconFallback = MakeRgba(0.0f, 0.0f, 0.0f, 0.10f);
  c.emptyDash = MakeRgba(0.0f, 0.0f, 0.0f, 0.30f);
  c.emptyPrimary = MakeRgba(0.09f, 0.09f, 0.11f, 0.96f);
  c.emptySecondary = MakeRgba(0.09f, 0.09f, 0.11f, 0.84f);
  // B7b-2：浅色主题下圆点与悬停同样要翻成深色（否则白点在明亮玻璃上等于消失）
  c.dotActive = MakeRgba(0.09f, 0.09f, 0.11f, 0.82f);
  c.dotInactive = MakeRgba(0.09f, 0.09f, 0.11f, 0.30f);
  c.hoverFill = MakeRgba(0.0f, 0.0f, 0.0f, 0.06f);
  c.hoverRim = MakeRgba(0.0f, 0.0f, 0.0f, 0.10f);
  c.pressFill = MakeRgba(0.0f, 0.0f, 0.0f, 0.11f);
  c.runningDot = MakeRgba(0.0f, 113.0f / 255.0f, 227.0f / 255.0f, 1.0f);   // #0071e3
  return c;
}

GlassLook LookForStrengthAndBlur(float s01, float b01) {
  // 顺序不能反：ApplyStrength 会覆盖 frost（"强折射更通透"），必须让它先跑完再套 blur。
  GlassLook look = LookForStrength(s01);
  look.frost = FrostForBlur(b01);
  // 配色：模糊越强，玻璃体越需要一点底色把"糊开的背景"压回可读；但**仍然半透**。
  //   b=0.6 → 0.342（2026-10-25 用户「更通透一点」：0.42 → 0.342，只降 alpha）。
  look.tint.baseAlpha = 0.24f + 0.17f * Clamp01(b01);
  return look;
}

float SquircleSdf(float x, float y, float w, float h, float r, float power) {
  if (w <= 0.0f || h <= 0.0f) return -1.0e9f;
  const float half = (w < h ? w : h) * 0.5f;
  if (r > half) r = half;
  if (r < 0.0f) r = 0.0f;

  const float hx = w * 0.5f;
  const float hy = h * 0.5f;
  // 核心矩形（内缩 r）之外的偏移量；两轴都可能为负（= 落在直边带里）
  const float qx = std::fabs(x - hx) - (hx - r);
  const float qy = std::fabs(y - hy) - (hy - r);
  const float px = qx > 0.0f ? qx : 0.0f;
  const float py = qy > 0.0f ? qy : 0.0f;

  // 角部用超椭圆范数代替欧氏范数 ⇒ 连续圆角；直边带（px/py 至少一个为 0）时
  // 该范数退化为一次式，结果与普通圆角矩形的 SDF 一致。
  float corner;
  if (power <= 2.001f || px <= 0.0f || py <= 0.0f) {
    corner = std::sqrt(px * px + py * py);
  } else {
    corner = std::pow(std::pow(px, power) + std::pow(py, power), 1.0f / power);
  }
  const float longest = qx > qy ? qx : qy;
  return corner + (longest < 0.0f ? longest : 0.0f) - r;
}

}  // namespace theme
}  // namespace mf
