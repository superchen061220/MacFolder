#pragma once
// MacFolder · probe/ShellDesktopLayer.h
// B1：桌面层（Progman / WorkerW / SHELLDLL_DefView）的**共享发现逻辑**。
// 抽出来的原因：三支探针（desktop-layer / dwm-backdrop / 将来的 duplication）都要找同一个
//   挂载目标；B1 实测发现 Win11 24H2+ 的结构与旧资料不同，若各写一份必然漂移。

#include <windows.h>

#include <string>
#include <vector>

namespace mf {

struct ShellDesktop {
  HWND progman = nullptr;
  std::vector<HWND> workerWs;      // 所有 WorkerW
  HWND mountTarget = nullptr;      // **挂载目标**（L1 的 SetParent 目标）
  HWND defView = nullptr;          // 桌面视图窗口
  bool defViewUnderProgman = false;   // true = Win11 24H2+ 结构
  std::wstring note;               // 给日志用的一句话说明

  bool ok() const { return mountTarget != nullptr; }
};

// 发现 + 触发 WorkerW 生成。内部只发一次 0x052C（发多了会累积出大量 WorkerW，B1 实测踩过）。
ShellDesktop DiscoverShellDesktop();

// 把窗口挂到桌面层；成功后它会成为"壁纸之上、普通窗口之下"的层级。
// 返回 true 表示 SetParent 成功。挂载后会重新 ShowWindow 一次
//   （B1 实测：SetParent 后 IsWindowVisible 可能变 0，需重新显示）。
bool MountToDesktopLayer(HWND hwnd, HWND mountTarget);

// 从桌面层摘下来（恢复为顶层）
bool UnmountFromDesktopLayer(HWND hwnd);

}  // namespace mf
