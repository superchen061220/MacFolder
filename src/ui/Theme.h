#pragma once
// MacFolder · ui/Theme.h
// iOS 26「Liquid Glass」设计令牌 —— **玻璃观感的唯一真源**（2026-10-22 全盘重做第一层）。
//
// 为什么单列一个文件：
//   旧版本把玻璃拆成了三处各写一份 —— Material.cpp 的 GlassParams、Renderer.cpp 里
//   一堆字面量（rgba(16,17,22,.30) / 0.55f 高光 / 0.28f 底缘阴影）、以及 UI-v8 文档的
//   token 表。三处必然分叉（KI-102 同族教训反复出现）。改成：文档只描述"为什么"，
//   数值只在这里，实现（GlassShader）与断言（--test-render）都从这里取。
//
// iOS 26 的玻璃和"毛玻璃"不是一回事，四个特征缺一不可：
//   ① **透镜边缘**：贴着轮廓有一圈窄而锐的折射带，背景在那里被"掰弯"（放大并向内偏折），
//      这是"厚玻璃"的关键；带宽窄、剖面向外陡、向内速衰。
//   ② **镜面环**：沿轮廓一圈 1px 级高光，亮度随该点法线与光源夹角变化（左上最亮、右下几乎消失），
//      底缘另有一道弱的反射光（bounce）。**不是均匀描边**。
//   ③ **中心通透**：中间不压暗、只轻微模糊 + 提亮 + 微增饱和；能看清背后的东西。
//   ④ **投影+内阴影**：外投影给出悬浮感，底缘内阴影让玻璃有厚度。
//
// ⚠ 与 D62 的取舍冲突一处：D62 明确"不压暗、不模糊面板外背景"。本令牌表**只作用于玻璃体内部**，
//   面板外的桌面像素一律不碰 —— 与 D62 不矛盾，且玻璃体本身的压暗量已降到 0（只加白纱），
//   故 D62 的"浅色清透"仍然成立。

#include <cstdint>

namespace mf {
namespace theme {

// ---- 颜色（直通 alpha，0–1）----
//   刻意不用 D2D1_COLOR_F：本表要被**纯 CPU 的 GlassShader** 消费，不能依赖 d2d 头。
struct Rgba {
  float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
};
constexpr Rgba MakeRgba(float r, float g, float b, float a) { return Rgba{r, g, b, a}; }
// 预乘分量（给合成器直接喂 BGRA 用）
inline void ToPremulBgra(const Rgba& c, uint8_t* out) {
  const float a = c.a < 0.0f ? 0.0f : (c.a > 1.0f ? 1.0f : c.a);
  out[0] = (uint8_t)(c.b * a * 255.0f + 0.5f);
  out[1] = (uint8_t)(c.g * a * 255.0f + 0.5f);
  out[2] = (uint8_t)(c.r * a * 255.0f + 0.5f);
  out[3] = (uint8_t)(a * 255.0f + 0.5f);
}

// ---- 几何 ----
struct Geometry {
  // 面板圆角（DIP）。iOS 26 的大面板用连续圆角（squircle），半径比 macOS 时代更大。
  float panelRadiusDip = 34.0f;
  // 收起态块的圆角 = 块宽 × 该比例（沿用 D43 端点保真口径：与静态收起态同源）
  float collapsedRadiusRatio = 0.25f;
  // 超椭圆指数。4.5 ≈ Apple 连续圆角；2 = 普通圆弧。命中测试仍走圆弧口径（见 FolderWindow）。
  float squirclePower = 4.5f;
  // 条目格圆角 / 图标圆角
  float tileRadiusDip = 16.0f;
  float iconRadiusDip = 11.0f;
};

// ---- 透镜（渐变折射带）----
struct Lens {
  // 折射带宽度（DIP）。窄而锐是 iOS 26 与"宽 bevel"（liquid-gl 那套）最明显的区别。
  float bandDip = 22.0f;
  // 带外缘的峰值向内位移（DIP）。太小看不出"厚玻璃"，太大背景糊成一团。
  float peakDispDip = 12.0f;
  // 剖面锐度：越外缘位移梯度越大。1 = 线性，>1 = 贴边陡降。
  float falloff = 2.0f;
  // 折射率（只用于文档含义与强度换算，不做 Snell 反解 —— 位移场直接给结果）
  float refractiveIndex = 1.52f;
  // 色散：R/B 通道相对 G 的位移差比例（iOS 26 上极微弱，只有边缘一圈）
  float chroma = 0.045f;
  // 中心区是否也做轻微"整体放大"（lens 的放大感）。1.0 = 不放大
  float centerMagnify = 1.0f;
};

// ---- 磨砂（中心）----
struct Frost {
  float blurSigmaDip = 0.6f;   // 只轻微模糊：iOS 26 玻璃看得清背后（首轮 0.9 偏奶）
  float saturate = 1.12f;
  float brightness = 1.02f;    // 提亮而非压暗（D62 口径）

  // ---- D77h（2026-10-27）：背景明暗自适应的两个上限（原先硬编码在 ComposeGlass 里）----
  //   为什么必须调小：D74 时代 `hasBg` 恒假、这段从不执行，所以 0.22 没人见过后果。
  //   D77 之后它真的在跑 —— 实测 **背景亮度 18 的暗壁纸 ⇒ 玻璃中心亮度 79（4.4 倍）**，
  //   那就是"发光的板"，与用户「深色下太亮、不通透」的裁决直接冲突。
  //   口径：暗侧只做"别塌成黑"的最低限度补光（约 1.6–2 倍背景亮度），存在感交给边光。
  float darkLiftGain = 0.10f;   // 暗背景最多往白抬多少（0 = 不抬）
  float veilGain = 0.18f;       // 亮背景最多压暗多少（保白字可读）
};

// ---- 染色 ----
struct Tint {
  // ---- D63（2026-10-22）：取消背景识别后的**基底** ----
  //   没有背景像素可读，玻璃只能自己给出一个底色 + 不透明度，靠 alpha 与桌面合成。
  //   base 取"中性灰"而不是冷白：纯白在亮壁纸上会让面板消失、在暗壁纸上又像蒙了层雾；
  //   2026-10-25 用户「玻璃板子太白了」后由 0.88/0.90/0.94 压到 0.58 中性灰。
  Rgba base = MakeRgba(0.30f, 0.30f, 0.30f, 1.0f);
  // 整体不透明度（0–1）。这是"纯 alpha 玻璃"的唯一旋钮。
  //   ⚠ 2026-10-22 曾压到 0.07（用户要"不要白色底，像玻璃一样透明"）——**已回退**：
  //     0.07 时"玻璃的存在感"全靠边缘，而旧断言（中心不透明 / 中心<边缘）不成立，
  //     门禁红了 3 条。真正的"无白底 + 仍有折射"要靠 GPU 材质链（WGC + HLSL），
  //     不是继续拧这个旋钮。在那条链落地前，这里维持 0.42 的可交付状态。
  float baseAlpha = 0.42f;

  // 浅色壁纸上的白纱：顶部厚、底部薄（模拟光从上方来）。
  // ⚠ 2026-10-22 首轮出图后下调过（0.14/0.07 → 0.09/0.04）：原来那一档把背景洗成了
  //   "奶白磨砂"，色相全丢，观感反而离玻璃更远。液态玻璃要能**看见背后**。
  Rgba top = MakeRgba(1.0f, 1.0f, 1.0f, 0.05f);
  Rgba bottom = MakeRgba(1.0f, 1.0f, 1.0f, 0.02f);
  // 冷色偏移（让玻璃不"脏"），叠在白纱之上
  Rgba cool = MakeRgba(0.80f, 0.87f, 1.0f, 0.02f);
};

// ---- 镜面环 ----
struct Specular {
  // 主环：宽度（DIP）与沿法线的亮度
  //   2026-10-22 首轮出图后由 1.2 加宽到 1.8：1.2px 在 96dpi 上几乎只有"半个像素高光"，
  //   会被抗锯齿吃掉，看起来像没有边光。
  float rimDip = 1.8f;
  float rimStrength = 0.85f;    // 最亮处 alpha
  float rimFloor = 0.06f;       // 最暗处（右下）alpha
  // 光源方向（度，屏幕坐标系：0=右，90=下）。默认左上 ⇒ -135°
  float lightAngleDeg = -135.0f;
  // 光源的"环境"抬升：让环不至于在背光面完全消失
  float ambient = 0.10f;
  // 底缘反射光（bounce）：模拟玻璃下方的桌面反光
  float bounceStrength = 0.22f;
  float bounceHeightDip = 2.4f;
  // 内侧次环（iOS 26 玻璃有一道很淡的第二层反光，宽约 3–5 DIP）
  float innerGlowStrength = 0.10f;
  float innerGlowWidthDip = 5.0f;

  // ---- D77（2026-10-25）：菲涅尔（掠射角反射）----
  //   与"镜面环"不是一回事：环的亮度随**法线·光向**变化（左上亮、右下灭），
  //   菲涅尔只看**掠射程度**（贴边即趋 1），所以在背光面也能留下白边 —— 这是
  //   iOS 26 玻璃"整圈都在发光"的来源，也是本项目此前与开源 Shader 派的差距之一。
  //   ⚠ **只推颜色、不推 alpha**：alpha 的带宽契约已被 `--test-render` 钉住，
  //     菲涅尔若也抬 alpha 会连带改到既有判据（那是另一批要单独申报的改动）。
  float fresnelStrength = 0.22f;      // 贴边最亮处的混白量
  float fresnelWidthRatio = 1.5f;     // 作用范围 = lens.bandDip × 该比例（≈33 DIP 渐隐）
};

// ---- 阴影 ----
struct Shadow {
  // 外投影（决定"悬浮"还是"贴在桌面上"）
  float outerOffsetYDip = 6.0f;
  float outerBlurDip = 18.0f;
  float outerAlpha = 0.18f;
  // 接触阴影（贴边那圈，让边不"发虚"）
  float contactOffsetYDip = 1.0f;
  float contactBlurDip = 2.5f;
  float contactAlpha = 0.20f;
  // 底缘内阴影（厚度感）
  float innerShadowAlpha = 0.16f;
  float innerShadowHeightDip = 14.0f;
};

// ---- B7b-1（2026-10-24）：**内容调色板**（浅 / 深主题）----
//   为什么单列：`settings.theme` 自 B6b 起一直是「写而不读」（面板上明写着"待 B7b"）。
//   本轮把它转成消费方。关键取舍 —— **只改"画在玻璃上的内容色"，不动玻璃令牌**：
//     · 玻璃的明暗自适应（暗处加白雾 / 亮处压暗）在 `Tint`/`Frost` 里已解决，
//       主题再改它 = 两个旋钮抢同一个观感（历史上这类双旋钮每次都打架）；
//     · **收起态块下方标签不在此列**：它画在桌面壁纸而不是玻璃上，与系统桌面图标标签
//       同口径（白字 + 深色投影），跟着主题变会在浅色壁纸上变成黑字黑影 = 读不出。
//     · `9+` 角标 / 失效徽标同理不动：它们自带高对比底盘，深浅底都成立。
//   ⚠ 本结构必须是**纯数据 + 纯函数**：`Theme.cpp` 不许 include <windows.h>
//     （它要被纯 CPU 的 GlassShader 与门禁探针共同消费；`auto` 的系统查询在 FolderWindow 侧）。
struct Content {
  // 条目名主色（alpha 由调用点乘：失效条目 ×0.60、形变期 ×nameAlpha）
  Rgba nameText = MakeRgba(1.0f, 1.0f, 1.0f, 1.0f);
  // 缺图标兜底方块（"没有图标也要看得见东西"，不许静默透明）
  Rgba iconFallback = MakeRgba(1.0f, 1.0f, 1.0f, 0.12f);
  // 空态：虚线框 / 主文案 / 次文案
  Rgba emptyDash = MakeRgba(1.0f, 1.0f, 1.0f, 0.34f);
  Rgba emptyPrimary = MakeRgba(1.0f, 1.0f, 1.0f, 0.96f);
  Rgba emptySecondary = MakeRgba(1.0f, 1.0f, 1.0f, 0.84f);
  // ---- B7b-2（2026-10-24）：分页圆点 + 悬停/按压 ----
  //   圆点（UI-v8 §5）：当前页 .90、其余 .32；仅 pageCount>1 时出现。
  Rgba dotActive = MakeRgba(1.0f, 1.0f, 1.0f, 0.90f);
  Rgba dotInactive = MakeRgba(1.0f, 1.0f, 1.0f, 0.32f);
  //   悬停：UI-v8 §5.1 第 4 行明确「条目已在玻璃面板内部，再叠一层半透明底违反 §4 硬规则 1；
  //   改用**玻璃高光**表达反馈」⇒ 这里是"淡填充 + 1px 内描边"，不是第二层玻璃。
  Rgba hoverFill = MakeRgba(1.0f, 1.0f, 1.0f, 0.10f);
  Rgba hoverRim = MakeRgba(1.0f, 1.0f, 1.0f, 0.16f);
  //   按压（UI-v8 §5.1：`--press-bg` .16）。缩放 .96 另议（见 B7b-2 的"不做"）。
  Rgba pressFill = MakeRgba(1.0f, 1.0f, 1.0f, 0.16f);
  // ---- B7b-3（F7 / D19）：运行中指示点 ----
  //   深色档 #0a84ff、浅色档 #0071e3（UI-v8 §11.2）。**不跟随 hover 的透明度**：
  //   它是状态而非反馈，必须一直清晰（失效条目仍是灰的，那种情况下不画）。
  Rgba runningDot = MakeRgba(10.0f / 255.0f, 132.0f / 255.0f, 255.0f / 255.0f, 1.0f);
};

// dark=true ⇒ 现有形态（白字，给"玻璃下面是暗背景"用）；false ⇒ 浅色主题（深字）。
Content ContentFor(bool dark);

// 把 alpha 乘到颜色上（保留 RGB）—— 各调用点的透明度梯度（0.60 失效 / nameAlpha）都走它，
//   避免"深色主题里 alpha 忘了乘"导致失效条目看起来和正常条目一样亮。
inline Rgba WithAlpha(const Rgba& c, float a) { return Rgba{c.r, c.g, c.b, a}; }

// ---- 汇总：一次玻璃的全部观感参数 ----
struct GlassLook {
  Geometry geo{};
  Lens lens{};
  Frost frost{};
  Tint tint{};
  Specular spec{};
  Shadow shadow{};
  // 折射强度（settings.glassStrength，0–1）在这里**只影响 Lens**，不影响染色/阴影：
  //   band = 16 + s×8、peak = 9 + s×7、chroma = 0.03 + s×0.04（0 不是"关掉"，是"最薄"）
  void ApplyStrength(float s01);
};

// strength → 换算后的 GlassLook（**唯一换算点**，与旧 GlassParamsForStrength 同职责）
GlassLook LookForStrength(float s01);
// 产品默认（light 主题、浅色壁纸）
GlassLook DefaultLook();

// ---- D67（2026-10-23）：背景模糊 = 独立旋钮 ----
//   用户原话：「iOS 样式的液态玻璃感，要透明，**可以自己调节背景模糊度**」。
//   必须先讲清一件容易绕进去的事：产品此前的"透明"是 ULW + 逐像素 alpha 0.42 —— 桌面像素
//   **原样**透上来（不模糊）；而 iOS 的"透明"是**背后先被模糊/掰弯、再填进玻璃体**。
//   所以 blur=0 就是此前那个形态，blur↑ 才逐渐变成 iOS 那样。两者是同一旋钮的两端。
//   ⇒ 唯一有意义的量是 σ，而不是 alpha。
Frost FrostForBlur(float b01);
// strength（透镜带）+ blur（中心磨砂）的合成换算。**产品唯一入口**。
GlassLook LookForStrengthAndBlur(float s01, float b01);

// 圆角 → squircle 的有向距离场（像素；>0 = 内部，单位 px）。
//   实现：矩形内缩 r 后的核心矩形 + 超椭圆角。两轴独立，故非方形面板也正确。
float SquircleSdf(float x, float y, float w, float h, float r, float power);

// 半径的 DIP→px 换算（唯一实现；Renderer 与断言都从这里取）
inline float DipToPx(float dip, float scale) { return dip * scale; }

}  // namespace theme
}  // namespace mf
