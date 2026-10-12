#pragma once
// MacFolder · common/Dpi.h
// B1：PerMonitorV2 感知 + DIP↔物理像素换算。口径见设计-v4 §7.7（以 DIP 计算、落屏乘 DPI）。

#include <windows.h>

#include <string>

namespace mf {

// 必须在创建任何窗口前调用（SetProcessDpiAwarenessContext 有进程级一次性语义）
void EnablePerMonitorDpiAwareness();

// 窗口 DPI（默认 96）
UINT DpiForWindow(HWND hwnd);

// 系统 DPI（主屏）
UINT SystemDpi();

float DpiScale(HWND hwnd);   // dpi/96.0f

// DIP → 物理像素（四舍五入）
int DipToPx(int dip, UINT dpi);
int PxToDip(int px, UINT dpi);

// 显示器工作区（含任务栏避让），多屏时按点所在显示器取
RECT WorkAreaForPoint(POINT pt);
RECT WorkAreaForWindow(HWND hwnd);

// 设备名（positions 映射的键），如 \\.\DISPLAY1
std::wstring MonitorDeviceName(POINT pt);
std::wstring MonitorDeviceName(HWND hwnd);

}  // namespace mf
