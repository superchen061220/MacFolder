#pragma once
// MacFolder · ui/DesktopBackdrop.h
// D77（2026-10-25）：**桌面宿主快照背板** —— 不读屏、不设 WDA 的背景源。
//
// 为什么需要它（承接 D74）：
//   D74 要求「本程序在任何截图/录屏下都可见」，而 DXGI 桌面复制要拿到"面板背后"就必须
//   `WDA_EXCLUDEFROMCAPTURE` 把自己排除 ⇒ 截图里窗口消失。两者语义互斥。
//   但本挂件是 **owner=Progman、浮在桌面图标之上** 的顶层窗，它背后只有「壁纸 + 图标」
//   （应用窗都在更上层）。于是只需抓**桌面宿主窗口**（Progman / 壁纸 WorkerW）：
//     PrintWindow(host, PW_RENDERFULLCONTENT)
//   宿主只画自己的内容，不含我们的窗口 ⇒ **不用 WDA、不破 D74**。
//   能力已由 `--probe-desktop-snapshot`（C1）证明：Progman 快照非黑 996/1000、
//   且同帧里品红标记窗 0 像素（本窗口不在快照里）。
//
// 与 DDA 路径的分工：
//   · DDA（CaptureService）= 常驻、增量、能看到别的窗口；需要 WDA 排除自己 ⇒ 产品不用。
//   · 本模块 = **一次性快照**、只看桌面层、约 5–20ms/次；在展开/预热时取一次即可，
//     静态壁纸下不会过时（图标变了会短暂陈旧，见 Refresh 的调用点）。
//
// 输出约定：**不透明 BGRA8，已完成 blur + saturate** —— 正是 `BackdropView` 要的输入
//   （GlassShader 只做折射，不再模糊；见 Backdrop.h 的字段约定）。

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mf {

struct DesktopBackdropResult {
  std::vector<uint8_t> bgra;       // 不透明 BGRA8，主模糊层，尺寸 = w × h，stride = w*4
  int w = 0;
  int h = 0;
  std::vector<uint8_t> sharpBgra;  // 可选：轻模糊透镜边缘层，尺寸 = sharpW × sharpH，与 screenRect 对齐
  int sharpW = 0;
  int sharpH = 0;
  RECT screenRect{};               // 这块像素在屏幕上的位置（物理像素）
  std::wstring hostKind;           // 诊断用："Progman" / "WorkerW"
};

// 找可用的桌面宿主窗口（Progman 优先，其次壁纸 WorkerW）。返回 nullptr = 找不到。
HWND FindDesktopHostWindow(std::wstring* kind = nullptr, RECT* hostRect = nullptr);

// 抓一次宿主 → 裁到 `cropScreen` → 高斯（σ 单位 DIP）+ 饱和度。
//   `sigmaDip` 取 `theme::FrostForBlur(backdropBlur).blurSigmaDip`（唯一换算点）。
//   失败时返回 false 并写 `err`（调用方退回 hasBg=false 的保底形态，不许静默）。
bool BuildDesktopBackdrop(const RECT& cropScreen, float sigmaDip, float saturate, int dpi,
                          DesktopBackdropResult* out, std::wstring* err);

// ---- D77b（2026-10-25）：拆成两步，供"全屏抓一次、按需裁剪"使用 ----
//   为什么必须拆（实测）：`PrintWindow(Progman)` 会逼 DWM 重画整个桌面，
//   即使在 worker 线程上也会抢合成资源 —— `--test-widget` 帧数 24→14、展开时长飙到 803ms。
//   而真正需要的只是"包围盒那一小块"。于是：全屏原图按需缓存（4s 或越界才重抓），
//   其余请求只做裁剪 + 模糊（1–3ms，不碰 DWM）。
bool CaptureDesktopHost(DesktopBackdropResult* out, std::wstring* err);   // 全屏原图（不裁不糊）
bool CropBlurBackdrop(const DesktopBackdropResult& full, const RECT& cropScreen,
                      float sigmaDip, float saturate, int dpi,
                      DesktopBackdropResult* out, std::wstring* err);

}  // namespace mf
