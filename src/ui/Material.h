#pragma once
// MacFolder · ui/Material.h
// B7a-2（2026-10-22）：液态玻璃的**CPU 材质链**（KI-207 口径变更：等价实现，不引 D2D 效果链）。
//
// 为什么是 CPU：
//   · 渲染器本身就是 WIC 软件目标（`ID2D1RenderTarget`）；D2D effects 需要 `ID2D1DeviceContext`
//     + D3D11 设备，等于再养一套资源与生命周期；
//   · B7a-1 实测：580×492 的抓帧回读 p95 只有 0.16–0.22ms。
//   · 视觉目标不变：blur →（C 段：位移）→ saturation → screen 镜面。
//
// 参数唯一真源 = UI-v8 §2.1 的 `soft` 预设；本文件只是**实现**，不放新参数。

#include <windows.h>

#include <cstdint>
#include <vector>

namespace mf {

struct GlassParams {
  float bezelDip = 14.0f;        // UI-v8 soft
  float glassThickness = 72.0f;  // 映射到位移图最大位移（C 段用）
  float refractiveIndex = 1.42f;
  float blur = 0.32f;            // 0–1 归一化"霜感"
  float saturation = 1.15f;      // 位移之后的饱和度倍率
  float specularSlope = 0.80f;
  int dpi = 96;
};

// `blur`(0–1) → 高斯 σ(像素)。UI-v8 §2.3 明确"不是同一量纲、需原生标定"；
// 这里取 σ = blur × 24 × dpi/96（soft 0.32 → 7.7px @96dpi），C 段再做数值标定。
float BlurSigmaPx(const GlassParams& p);

// 三趟 box blur 近似高斯（O(n)，与半径无关）；输入 BGRA8、opaque。
// 边界用 clamp（与 CSS backdrop-filter 的 edge-duplicate 观感一致）。
void BlurBox3(const uint8_t* src, int w, int h, int stride, int radius,
              std::vector<uint8_t>* dst);

// 逐像素饱和度（luma 保持）。sat = 1 时逐字节不变。
void Saturate(uint8_t* bgra, int w, int h, int stride, float sat);

// 抓帧原图 → 材质背板（blur + saturation）。返回 false = 参数/尺寸非法。
bool PrepareBackdrop(const uint8_t* src, int w, int h, int stride, const GlassParams& params,
                     std::vector<uint8_t>* dst);

// 圆角矩形到边缘的距离（像素，正值在内部）；供 C 段的位移图与镜面使用。
float RoundedRectEdgeDistance(float x, float y, float w, float h, float radius);

}  // namespace mf
