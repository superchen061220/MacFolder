#pragma once
// MacFolder · ui/GlassShader.h
// iOS 26「Liquid Glass」**逐像素合成器**（2026-10-22 全盘重做第二层）。
//
// 为什么从"渲染器里叠 D2D 画笔"改成"CPU 出一张玻璃像素图"：
//   iOS 26 的玻璃是**光学**的，不是**装饰**的。它要的效果里，有三件 D2D 画笔做不到：
//     ① 边缘的**透镜弯折** —— 每个像素要按"到轮廓的距离 + 法线方向"去**别处**采样背景；
//     ② 镜面环的亮度随**该点法线与光源夹角**连续变化（同一圈描边的上下左右亮度不同）；
//     ③ 底缘内阴影要**贴着轮廓**（含圆角）衰减，而不是沿一条矩形渐变。
//   这三件都必须逐像素算。D2D 能做的是"均匀描边 + 线性渐变"，那正是"毛玻璃卡片"的样子，
//   而不是玻璃。
//
// 代价与上限（实测记录，别凭直觉猜）：
//   · 一块 325×452 的面板 ≈ 14.7 万像素，纯 CPU 合成含 3 通道双线性采样，预期 2–5ms；
//   · 但**只在几何或背板变化时重算**：展开动画期间几何每帧在变，因此按
//     (面板矩形, 圆角, 观感, 背板序号) 做缓存，命中就直接复用上一张（画的时候由 D2D 缩放）。
//     缩放一张玻璃贴图的代价远低于重算透镜场。
//
// 输入约定：
//   · `BackdropView` = **已模糊**的背板（只有 blur + saturation，**不含折射**）。
//     折射由本模块做，否则会二次弯折。
//   · 坐标全是屏幕物理像素；背板可能比面板小（被桌面裁切），采样一律 clamp 到边缘。

#include <windows.h>

#include <cstdint>
#include <vector>

#include "ui/Theme.h"

namespace mf {

// 背板视图（不拥有像素，只在本次调用期间有效）
struct BackdropView {
  const uint8_t* bgra = nullptr;   // 直通 alpha 或预乘都可（本模块只读 RGB 分量）
  int w = 0;
  int h = 0;
  int stride = 0;                  // 字节
  RECT screenRect{};               // 这块像素在屏幕上的矩形
  bool valid() const {
    return bgra != nullptr && w > 0 && h > 0 && stride >= w * 4 &&
           screenRect.right > screenRect.left && screenRect.bottom > screenRect.top;
  }
};

// 一块玻璃的几何 + 观感
struct PlateSpec {
  int w = 0;                       // 面板像素宽（输出贴图尺寸）
  int h = 0;
  RECT panelScreen{};              // 面板在屏幕上的矩形（用于对齐背板采样）
  float radiusPx = 30.0f;
  float scale = 1.0f;              // dpi/96，用于把 DIP 令牌换成 px
  theme::GlassLook look{};
  // D70（2026-10-23）：玻璃体不透明度。有背板时 ComposeGlass 的 alpha 恒 1（背景像素已在
  //   贴图里）⇒ 用户实测「背景不透明」打回。0.85 = 85% 模糊背景 + 15% 真透（桌面锐利像素
  //   从后面补进来，与模糊层是同一场景，混合即"blur×0.85 + sharp×0.15"）。
  float opacity = 1.0f;
  bool valid() const {
    return w > 0 && h > 0 && panelScreen.right > panelScreen.left &&
           panelScreen.bottom > panelScreen.top;
  }
};

// 合成一块玻璃贴图（**预乘 BGRA**，尺寸 = spec.w × spec.h，stride = w*4）。
//   · alpha 通道 = squircle 覆盖率（轮廓外为 0）⇒ 调用方直接 DrawBitmap 即可，不必再裁剪。
//   · 外投影**不在**这里（它落在轮廓之外，会被窗口矩形裁掉）；仍由渲染器用细描边近似。
// 返回 false = 参数非法/分配失败。
bool ComposeGlass(const BackdropView& backdrop, const PlateSpec& spec,
                  std::vector<uint8_t>* out);

// 无背板时的保底合成（只有白纱 + 镜面环 + 内阴影，轮廓外透明）。
//   用途：抓帧未就绪的第一帧、以及 --test-render 这类不接触真实桌面的门禁。
bool ComposeGlassFallback(const PlateSpec& spec, std::vector<uint8_t>* out);

// ---- 供断言用的可判定量（不是"看起来像"，是能被反证的数值）----
//   · 透镜证据：给定面板局部像素，返回它**实际采样**的背板偏移量（px，向外为正）。
//     探针据此断言"边缘带确实把背景掰弯了、中心没有"。
//   · 镜面证据：给定像素的方向（法线），返回该处的镜面环强度。
//   这两个函数与 ComposeGlass **共用同一份实现**（单一真源，KI-102 纪律）。
struct LensSample {
  float outwardX = 0.0f;
  float outwardY = 0.0f;
  float distanceToEdge = 0.0f;   // 正值在内部
  float coverage = 0.0f;         // 0–1
};
LensSample SampleLensAt(const PlateSpec& spec, float x, float y);

// 镜面环在该点（按已归一化的**向外**法线）的 alpha。
float RimAlphaAt(const PlateSpec& spec, float nx, float ny, float distanceToEdge);

}  // namespace mf
