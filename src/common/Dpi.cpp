#include "common/Dpi.h"

#include <shellscalingapi.h>   // SetProcessDpiAwarenessContext / GetDpiForWindow
#include <shlwapi.h>          // 仅用于 PathFileExists 之类的辅助（B1 暂不用）

#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "user32.lib")

namespace mf {
namespace {

using SetCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
SetCtxFn g_setCtx = nullptr;

bool TryLoadSetCtx() {
  if (g_setCtx) return true;
  HMODULE h = GetModuleHandleW(L"user32.dll");
  if (!h) return false;
  g_setCtx = reinterpret_cast<SetCtxFn>(GetProcAddress(h, "SetProcessDpiAwarenessContext"));
  return g_setCtx != nullptr;
}

}  // namespace

void EnablePerMonitorDpiAwareness() {
  if (TryLoadSetCtx()) {
    // PerMonitorV2：每个显示器独立 DPI，且收到 WM_DPICHANGED
    if (g_setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
  }
  // 兜底：Win10 之前的系统只有 system-DPI 感知
  SetProcessDPIAware();
}

UINT DpiForWindow(HWND hwnd) {
  if (hwnd) {
    using Fn = UINT(WINAPI*)(HWND);
    static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    // 2026-11-01：`GetDpiForWindow` 对**正在销毁/已失效**的 HWND 返回 0（不是 96）。
    //   直接把它传出去会让 `dpi_ = 0`，下游 `panel.l / (dpi/96)` 得 inf/NaN、`Scale()`
    //   把全部几何压成 0（窗口变 0×0 或整块不可见）。这里统一收敛到 96。
    if (fn) {
      const UINT dpi = fn(hwnd);
      return dpi ? dpi : 96;
    }
  }
  return 96;
}

UINT SystemDpi() {
  HDC hdc = GetDC(nullptr);
  UINT dpi = hdc ? (UINT)GetDeviceCaps(hdc, LOGPIXELSY) : 96;
  if (hdc) ReleaseDC(nullptr, hdc);
  return dpi ? dpi : 96;
}

float DpiScale(HWND hwnd) { return DpiForWindow(hwnd) / 96.0f; }

int DipToPx(int dip, UINT dpi) { return (int)(((long long)dip * dpi + 48) / 96); }
int PxToDip(int px, UINT dpi) { return (int)(((long long)px * 96 + dpi / 2) / dpi); }

RECT WorkAreaForPoint(POINT pt) {
  HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  RECT out{0, 0, 0, 0};
  if (mon && GetMonitorInfoW(mon, &mi)) return mi.rcWork;
  // 兜底：用 SPI_GETWORKAREA
  if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &out, 0)) return out;
  int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);
  return RECT{0, 0, cx, cy};
}

RECT WorkAreaForWindow(HWND hwnd) {
  RECT r{};
  if (hwnd && GetWindowRect(hwnd, &r)) {
    POINT pt{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    return WorkAreaForPoint(pt);
  }
  return WorkAreaForPoint(POINT{0, 0});
}

namespace {

struct MonEnumCtx {
  POINT pt;
  std::wstring name;
};

BOOL CALLBACK MonitorEnumProc(HMONITOR mon, HDC, LPRECT, LPARAM lp) {
  auto* ctx = reinterpret_cast<MonEnumCtx*>(lp);
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(mon, &mi)) return TRUE;
  POINT c{(ctx->pt.x), (ctx->pt.y)};
  if (PtInRect(&mi.rcMonitor, c)) {
    ctx->name = mi.szDevice;
    return FALSE;  // 命中即停
  }
  return TRUE;
}

}  // namespace

std::wstring MonitorDeviceName(POINT pt) {
  MonEnumCtx ctx{pt, L""};
  EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc, reinterpret_cast<LPARAM>(&ctx));
  if (ctx.name.empty()) return L"\\\\.\\DISPLAY1";  // 兜底，不让 positions 键为空
  return ctx.name;
}

std::wstring MonitorDeviceName(HWND hwnd) {
  RECT r{};
  if (hwnd && GetWindowRect(hwnd, &r)) {
    return MonitorDeviceName(POINT{(r.left + r.right) / 2, (r.top + r.bottom) / 2});
  }
  return MonitorDeviceName(POINT{0, 0});
}

}  // namespace mf
