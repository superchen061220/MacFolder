#pragma once
// MacFolder · ui/GpuGlass.h
// iOS 26 液态玻璃的 **GPU 内核**（2026-10-22，用户「以收益最大的规格尝试，无所谓风险」）。
//
// 为什么把材质搬到 GPU：
//   ① 折射必须逐像素采样"别处的背景"。CPU 版（GlassShader）每像素 3 次双线性 + p-范数，
//      325×452 要 3–5ms，且**背景还得先被 CPU 回读一次**（Map），那是整条链最贵的一步；
//   ② GPU 版：duplication 纹理本来就在显存里，`CopySubresourceRegion` 到一张 SRV 纹理即可，
//      **零 CPU 回读**，一个全屏 quad 的像素着色器就能做完全部光学；
//   ③ 着色器里可以写真正的闭式法线 / 逐通道色散 / 菲涅尔边光，而不必为了 CPU 预算做近似。
//
// 与 CPU 版的关系：
//   · `theme::GlassLook` 仍是**参数的唯一真源** —— 本模块只吃扁平化后的数值，不自己发明常量；
//   · 两条实现要能做 **parity 对照**（`--probe-gpu-glass` 会同时出 CPU / GPU 两张图），
//     否则就是"两处各写一份观感"（KI-102 同族）。
//
// 着色器：
//   内嵌 HLSL（ps_5_0），运行时 `D3DCompile` 编译（不引入构建期 fxc 依赖，也不加 .cso 产物）。
//   数学口径移植自 `shayann07/liquidglass`（Apache-2.0）的 Unity/HLSL 端口：
//     · rim **向外**采样（向内采样只是模糊，没有厚度感）
//     · 法线用**闭式解**（宽差分会沿胶囊体中轴翻转）
//     · 色散 = 三个通道用略微不同的位移比例
//   许可证与出处见 third_party/liquid-glass/PROVENANCE.md。

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

// 前置声明：本头文件不引入 d3d11.h（用了它的模块自己 include）。
//   `ID3D11Texture2D` 是 COM 接口，指针参数用前置声明足够。
struct ID3D11Texture2D;

struct ID3D11Device;
struct ID3D11ShaderResourceView;
struct ID3D11RenderTargetView;

namespace mf {

// 一块玻璃的**扁平化**参数（与 theme::GlassLook 一一对应；换算见 `ParamsFromLook`）
struct GpuGlassParams {
  int w = 0;                     // 输出 RT 宽（px）
  int h = 0;
  float radiusPx = 30.0f;        // squircle 半径
  float squirclePower = 4.5f;    // 超椭圆指数
  // 透镜
  float bandPx = 22.0f;
  float peakPx = 12.5f;
  float falloff = 2.0f;
  float chroma = 0.05f;
  // 镜面环
  float rimPx = 1.8f;
  float rimStrength = 0.85f;
  float rimFloor = 0.06f;
  float rimAmbient = 0.10f;
  float lightAngleDeg = -135.0f;
  float bounceStrength = 0.22f;
  float bounceHeightPx = 2.4f;
  float innerGlowStrength = 0.10f;
  float innerGlowWidthPx = 5.0f;
  // 内阴影
  float innerShadowAlpha = 0.16f;
  float innerShadowHeightPx = 14.0f;
  // 底色（无背板时）/ 染色
  float tintTopA = 0.09f;
  float tintBottomA = 0.04f;
  float saturate = 1.12f;
  float brightness = 1.02f;
  float baseAlpha = 1.0f;        // 有背板时 = 1（不透明贴图）；无背板 = theme::Tint::baseAlpha
  // 几何：玻璃在屏幕上的矩形 / 背板纹理覆盖的屏幕矩形（决定采样 UV）
  RECT glassScreen{};
  RECT backdropScreen{};
  // 可选：双尺度透镜边缘轻模糊层（CPU 探针/回读路径）；nullptr = 单纹理退化
  const uint8_t* sharpBackdrop = nullptr;
  int sharpW = 0;
  int sharpH = 0;
  int sharpStride = 0;
  float lensSharpMix = 0.86f;
};

// 从 Theme 令牌生成 GPU 参数（**唯一换算点**，别在别处重算）
GpuGlassParams ParamsFromLook(const struct PlateSpec& spec, const RECT& glassScreen,
                              const RECT& backdropScreen);

class GpuGlass {
 public:
  GpuGlass() = default;
  ~GpuGlass();
  GpuGlass(const GpuGlass&) = delete;
  GpuGlass& operator=(const GpuGlass&) = delete;

  // 建 D3D11 设备（硬件优先，失败退 WARP）+ 编译内嵌着色器。**不要求调用方初始化 COM**（本模块自管）。
  bool Init(std::wstring* err);
  void Shutdown();
  bool ready() const;

  // 探针/对照用：给一张 CPU 侧 BGRA8 背板，返回预乘 BGRA8 的玻璃图（**有一次回读**）。
  //   `outBgra` 尺寸 = w*h*4，stride = w*4，预乘 alpha，top-down。
  bool RenderToCpu(const GpuGlassParams& p, const uint8_t* backdrop, int bw, int bh, int bstride,
                   std::vector<uint8_t>* outBgra, std::wstring* err);

  // 产品路径：背板已经是 D3D11 纹理（duplication 帧）⇒ 全程显存，不回读。
  //   返回的 outTex 是 R8G8B8A8_UNORM、带 alpha（预乘）的 RT 纹理，由调用方持有（AddRef）。
  bool RenderToTexture(const GpuGlassParams& p, ID3D11Texture2D* backdrop, int backdropW,
                       int backdropH, ID3D11Texture2D** outTex, bool swapOut,
                       std::wstring* err);

  // ---- G4（2026-10-23）：产品路径·外部设备 + 直渲 DComp surface ----
  //   InitOnDevice：复用调用方的 D3D11 设备（= CompositionHost 的设备），
  //   这样着色器可以直接渲染进 DComp surface 的纹理（零拷贝零回读）。
  //   ⚠ 与 Init() 互斥（先到先得）；设备由调用方持有，本类不 AddRef 之外的生死管理。
  bool InitOnDevice(::ID3D11Device* dev, std::wstring* err);
  //   直渲：背板 SRV + 调用方 RTV（= DComp 玻璃 surface 纹理的 RTV）。
  //   swapOut=false：输出 float4(c.bgr*a, a)（R8G8B8A8 重解释 BGRA 字节序，探针/回读用）；
  //   swapOut=true ：输出 float4(c*a, a)（真 B8G8R8A8 RT，DComp surface 用）。
  bool RenderToRtv(const GpuGlassParams& p, ::ID3D11ShaderResourceView* bgSrv,
                   ::ID3D11RenderTargetView* rtv, bool swapOut, float vpX, float vpY,
                   std::wstring* err);

  // 编译/初始化过程中的诊断（着色器报错原文会在这里）
  const std::wstring& lastError() const;

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace mf
