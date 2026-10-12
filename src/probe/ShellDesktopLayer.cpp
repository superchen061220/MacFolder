#include "probe/ShellDesktopLayer.h"

#include "common/Log.h"

namespace mf {
namespace {

constexpr wchar_t kWorkerWClass[] = L"WorkerW";
constexpr wchar_t kDefViewClass[] = L"SHELLDLL_DefView";
constexpr UINT WM_SPAWN_WORKERW = 0x052C;

struct EnumCtx {
  ShellDesktop* out = nullptr;
};

BOOL CALLBACK EnumWorkerWProc(HWND hwnd, LPARAM lp) {
  auto* ctx = reinterpret_cast<EnumCtx*>(lp);
  wchar_t cls[256]{};
  GetClassNameW(hwnd, cls, 256);
  if (wcscmp(cls, kWorkerWClass) == 0) {
    ctx->out->workerWs.push_back(hwnd);
    // 旧结构：SHELLDLL_DefView 在这个 WorkerW 之下 → 该 WorkerW 就是桌面层宿主
    HWND dv = FindWindowExW(hwnd, nullptr, kDefViewClass, nullptr);
    if (dv) {
      ctx->out->mountTarget = hwnd;
      ctx->out->defView = dv;
      ctx->out->defViewUnderProgman = false;
    }
  }
  return TRUE;
}

}  // namespace

ShellDesktop DiscoverShellDesktop() {
  ShellDesktop d;
  d.progman = FindWindowW(L"Progman", L"Program Manager");

  // ⚠ 只发一次。每发一次 Progman 就可能新建一个 WorkerW —— B1 实测循环发送累积出 300 个。
  if (d.progman) {
    SendMessageTimeoutW(d.progman, WM_SPAWN_WORKERW, 0, 0, SMTO_NORMAL, 1000, nullptr);
  }

  // 等 shell 建完窗口：轮询"找到没有"，不重复发消息
  for (int i = 0; i < 20; ++i) {
    d.workerWs.clear();
    d.mountTarget = nullptr;
    d.defView = nullptr;
    EnumCtx ctx{&d};
    EnumWindows(EnumWorkerWProc, reinterpret_cast<LPARAM>(&ctx));
    if (d.mountTarget) break;
    Sleep(50);
  }

  // Win11 24H2+ 结构（B1 本机实测，2026-10-12）：
  //   Progman
  //     ├─ SHELLDLL_DefView      ← 桌面视图（旧版在 WorkerW 下，新版在 Progman 下）
  //     ├─ SysListView32
  //     └─ WorkerW               ← 真正的"桌面层"宿主（Progman 的**子窗口**）
  // 旧资料说的"找含 SHELLDLL_DefView 的 WorkerW"在本机失效 → 回退到这条路径。
  if (!d.mountTarget && d.progman) {
    HWND dv = FindWindowExW(d.progman, nullptr, kDefViewClass, nullptr);
    if (dv) {
      d.defViewUnderProgman = true;
      d.defView = dv;
      HWND inner = FindWindowExW(d.progman, nullptr, kWorkerWClass, nullptr);
      if (inner) {
        d.mountTarget = inner;
        bool known = false;
        for (HWND h : d.workerWs) {
          if (h == inner) { known = true; break; }
        }
        if (!known) d.workerWs.push_back(inner);
      }
      d.note = L"SHELLDLL_DefView 在 Progman 之下（Win11 24H2+ 结构）；挂载目标=Progman 名下的 WorkerW 子窗口";
    }
  }

  if (!d.note.empty()) {
    // 已设置
  } else if (d.mountTarget) {
    d.note = L"旧结构：挂载目标=含 SHELLDLL_DefView 的 WorkerW";
  } else {
    d.note = L"未找到可挂载的桌面层窗口（Progman 与 WorkerW 都不可用）";
  }
  return d;
}

bool MountToDesktopLayer(HWND hwnd, HWND mountTarget) {
  if (!hwnd || !mountTarget) return false;
  HWND old = SetParent(hwnd, mountTarget);
  if (!old) {
    mf::Log::Error(std::wstring(L"MountToDesktopLayer: SetParent 失败 err=") +
                   std::to_wstring(GetLastError()));
    return false;
  }
  // B1 实测：SetParent 后窗口不可见（IsWindowVisible=0），必须重新 Show 一次
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
  return true;
}

bool UnmountFromDesktopLayer(HWND hwnd) {
  if (!hwnd) return false;
  if (!SetParent(hwnd, nullptr)) {
    mf::Log::Error(std::wstring(L"UnmountFromDesktopLayer: SetParent(NULL) 失败 err=") +
                   std::to_wstring(GetLastError()));
    return false;
  }
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  return true;
}

}  // namespace mf
