#pragma once
// MacFolder · ui/Material.h
// B7a-2（2026-10-22）：液态玻璃的**CPU 材质链**（KI-207 口径变更：等价实现，不引 D2D 效果链）。
//
// 算法来源（均为 MIT，产品端按数学重写为 C++，不逐行复制）：
//   · Snell 1D 剖面 / convexSquircle / 圆角矩形铺开：
//     `@avenra/liquid-glass` 1.2.0，© DevSam7t3，MIT
//     https://github.com/DevSam7t3/liquid-glass
//   · 三通道不同位移比例（色散）：
//     `liquid-glass-js` 0.1.0，© 2026 Eamon Liu，MIT
//     https://github.com/eamonliu/liquid-glass-js
//   许可证全文：third_party/liquid-glass/LICENSE；来源核对：同目录 PROVENANCE.md。
//   D61（2026-10-22）已取消产品端零依赖限制；本模块仍保持**零运行时依赖**（纯 C++）。
//
// 为什么是 CPU：
//   · 渲染器本身就是 WIC 软件目标（`ID2D1RenderTarget`）；D2D effects 需要 `ID2D1DeviceContext`
//     + D3D11 设备，等于再养一套资源与生命周期；
//   · B7a-1 实测：580×492 的抓帧回读 p95 只有 0.16–0.22ms。
//   · 视觉目标不变：blur → 位移 → saturation →（Renderer 侧 screen 镜面）。
//
// 参数唯一真源 = UI-v8 §2.1 的 `soft` 预设；本文件只是**实现**，不放新参数。
// C 段（2026-10-22）的算法来源与标定见 docs/液态玻璃开源实现调研-v1.md。

#include <windows.h>

#include <cstdint>
#include <vector>

namespace mf {

struct GlassParams {
  float bezelDip = 14.0f;        // UI-v8 soft
  float glassThickness = 72.0f;  // 映射到位移图最大位移（含 0.5 标定，见 .cpp）
  float refractiveIndex = 1.42f;
  float blur = 0.32f;            // 0–1 归一化"霜感"
  float saturation = 1.15f;      // 位移之后的饱和度倍率
  float specularSlope = 0.80f;
  int dpi = 96;
};

// `blur`(0–1) → 高斯 σ(像素)。UI-v8 §2.3 明确"不是同一量纲、需原生标定"；
// 这里取 σ = blur × 24 × dpi/96（soft 0.32 → 7.7px @96dpi）。
float BlurSigmaPx(const GlassParams& p);

// 三趟 box blur 近似高斯（O(n)，与半径无关）；输入 BGRA8、opaque。
// 边界用 clamp（与 CSS backdrop-filter 的 edge-duplicate 观感一致）。
void BlurBox3(const uint8_t* src, int w, int h, int stride, int radius,
              std::vector<uint8_t>* dst);

// 逐像素饱和度（luma 保持）。sat = 1 时逐字节不变。
void Saturate(uint8_t* bgra, int w, int h, int stride, float sat);

// 抓帧原图 → 材质背板（blur + saturation）。返回 false = 参数/尺寸非法。
// ⚠ 这是**无折射**的旧路径（B 段），保留给收藏夹小图/回退与既有断言；产品主路径见
//   `PrepareGlassBackdrop`。
bool PrepareBackdrop(const uint8_t* src, int w, int h, int stride, const GlassParams& params,
                     std::vector<uint8_t>* dst);

// 圆角矩形到边缘的距离（像素，正值在内部）；供位移图与镜面使用。
float RoundedRectEdgeDistance(float x, float y, float w, float h, float radius);

// ---- C 段（2026-10-22）：折射位移 ----
//
// 1D 剖面：Avenra `convexSquircle`，t∈[0,1]（0=外缘，1=内缘）。
float GlassProfile(float t);

// 该剖面在 t 处的**有效**横向位移（px）。t=0（外缘）最大、t→1（内缘）→0。
// 已含 `feDisplacementMap` 语义标定（有效位移 = 库 1D 表的 0.5 倍，见 .cpp 注释）。
float Displacement1D(float t, const GlassParams& params);

// 位移场：按**面板几何**预计算一次、跨帧复用（展开期间几何不变）。
//   dx/dy = 像素位移（正 = 右/下），0 = 不折射；
//   panelLocal = 面板在**这张位图里**的矩形（屏幕矩形减抓帧区域原点）。
struct GlassField {
  int w = 0;
  int h = 0;
  int panelLeft = 0;
  int panelTop = 0;
  int panelW = 0;
  int panelH = 0;
  float radiusPx = 0.0f;
  float maxDisp = 0.0f;
  std::vector<float> dx;
  std::vector<float> dy;
  bool valid() const {
    return w > 0 && h > 0 && dx.size() == (size_t)w * (size_t)h && dy.size() == dx.size();
  }
};

bool BuildGlassField(int w, int h, const RECT& panelLocal, float radiusPx,
                     const GlassParams& params, GlassField* out);

// 社区模型（`liquid-gl` 3.0.0，MIT，© NaughtyDuk）：
//   片元着色器的 `edgeFactor / offsetAmt / centreBlend` 移植为 CPU 位移场 ——
//   宽平滑折射带（`bevelWidth`）+ 锐利边缘（`edge^10 * bevelDepth`）+ 中心不折射。
//   归一化默认值：bevelWidth .15 / refraction .01 / bevelDepth .08（按面板 minDim 换算 px）。
//   来源与许可证：third_party/liquid-gl/PROVENANCE.md。
bool BuildGlassFieldSmooth(int w, int h, const RECT& panelLocal, float radiusPx, GlassField* out);

// 对已模糊的背板做**双线性折射采样**（三通道各一次，R/B 用 ±chroma 的不同位移比例）。
// src 必须 = w×h 的 BGRA8；dst 会被重写。field 尺寸与 w/h 不一致时返回（不写 dst）。
void ApplyRefraction(const uint8_t* src, int w, int h, int stride, const GlassField& field,
                     float chroma, std::vector<uint8_t>* dst);

// 产品主路径：blur → 折射 → saturation。field 无效/尺寸不符时退化为 `PrepareBackdrop`。
bool PrepareGlassBackdrop(const uint8_t* src, int w, int h, int stride, const GlassField& field,
                          const GlassParams& params, std::vector<uint8_t>* dst);

// 色散强度（实现常量，**不是** schema / UI 参数）。0.06 ⇒ 边缘 R/B 相对位移差 ±6%。
constexpr float kGlassChroma = 0.06f;

// `settings.glassStrength`（0–1）→ 折射参数的**唯一换算点**（UI-v8 §5）：
//   n = 1.20 + s×0.60、bezelWidth = 8 + s×20 DIP；越界收窄到 [0,1]。
//   其余字段（thickness / blur / saturation / specular）保持 soft 预设。
GlassParams GlassParamsForStrength(double strength);

}  // namespace mf
