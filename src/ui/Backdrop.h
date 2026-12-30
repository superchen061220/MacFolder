#pragma once
// MacFolder · ui/Backdrop.h
// 玻璃**背板视图**（2026-10-25 项目整理轮：原先 `GlassShader.h` 与 `Renderer.h`
// 各定义了一份字段与 `valid()` 完全相同的结构体，逐字段搬运重复 3 次）。
//
// 约定（两份旧注释合并，别丢）：
//   · 不拥有像素，只在本次调用期间有效（调用方负责生命周期）；
//   · `screenRect` = 这块像素在屏幕上的矩形（物理像素）。渲染器用
//     `screenRect - origin` 把它落到本帧位图里（origin = viewportOverride / layout.widget）；
//   · 数据 = 已完成 blur + saturation 的 BGRA8；直通 alpha 或预乘都可（合成器只读 RGB）；
//   · 不提供时行为与 B7a-2 之前完全一致（保底路径）。
//
// 两个名字指向同一类型：`BackdropView` 是玻璃合成器的叫法，`BackdropInput` 是
// `RenderInput::backdrop` 的叫法 —— 历史上分开定义过，现在只保留一个定义。

#include <windows.h>

#include <cstdint>

namespace mf {

struct BackdropView {
  const uint8_t* bgra = nullptr;
  int w = 0;
  int h = 0;
  int stride = 0;                  // 字节
  RECT screenRect{};
  // 可选：双尺度透镜边缘轻模糊层（nullptr = 单尺度退化，与既有行为完全兼容）
  const uint8_t* sharpBgra = nullptr;
  int sharpW = 0;
  int sharpH = 0;
  int sharpStride = 0;
  bool valid() const {
    return bgra != nullptr && w > 0 && h > 0 && stride >= w * 4 &&
           screenRect.right > screenRect.left && screenRect.bottom > screenRect.top;
  }
  bool hasSharp() const {
    return valid() && sharpBgra != nullptr && sharpW > 0 && sharpH > 0 &&
           sharpStride >= sharpW * 4;
  }
};

using BackdropInput = BackdropView;

}  // namespace mf
