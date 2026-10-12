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

  // ⚠⚠ B1 复检实测（2026-10-12，test-mount / test-settle）—— 这里是**产品级前提被破坏**的地方：
  //   ① SetParent 是跨进程重挂，explorer 会**异步**把这个新的子窗口摆到 (0,0)；
  //      实测：挂载前 (300,240) 的窗口，挂载后变成 (0,0)-(120,120)。
  //   ② 该异步布局**发生在 SetParent 返回之后** —— 所以**在本函数内部**补 SetWindowPos
  //      **无效**：实测内部摆回并连续校验通过（连两次读取都是 (300,240)），
  //      但函数一返回，调用方立刻读到 (0,0)。内部校验是**假阳性**（校验早于 explorer 落定）。
  //   ③ 只有**在挂载返回之后**由调用方重新定位才稳定：实测外部 SetWindowPos 后
  //      50/150/400/800/1500ms 五次采样全部保持 (300,240)。
  //   ⇒ 结论：**位置复原必须由调用方在 MountToDesktopLayer 返回后完成**，
  //     本函数不再假装能自己搞定（原先"内部摆回一次"的写法是错的，已移除）。
  //     调用方用下面 RelocateAfterMount()，它会在挂载后等待 explorer 落定再定位并**外部复核**。
  return true;
}

bool RelocateAfterMount(HWND hwnd, int x, int y) {
  if (!hwnd) return false;
  // 等 explorer 的异步布局落定：矩形连续 300ms 不变视为稳定
  RECT prev{};
  if (!GetWindowRect(hwnd, &prev)) return false;
  int stable = 0;
  for (int waited = 0; waited < 2000; waited += 50) {
    Sleep(50);
    RECT now{};
    if (!GetWindowRect(hwnd, &now)) break;
    if (now.left == prev.left && now.top == prev.top) {
      if (++stable >= 6) break;
    } else {
      stable = 0;
      prev = now;
    }
  }

  // 摆到目标并**外部复核**（连读两次，中间隔 200ms，都属于"挂载已返回"之后）
  for (int i = 0; i < 6; ++i) {
    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Sleep(200);
    RECT a{}, b{};
    if (GetWindowRect(hwnd, &a) && a.left == x && a.top == y) {
      Sleep(200);
      if (GetWindowRect(hwnd, &b) && b.left == x && b.top == y) {
        wchar_t buf[200]{};
        _snwprintf_s(buf, _TRUNCATE, L"RelocateAfterMount: 位置复核通过 (%d,%d)（第 %d 次）", x, y,
                     i + 1);
        mf::Log::Info(buf);
        return true;
      }
    }
  }
  RECT now{};
  GetWindowRect(hwnd, &now);
  wchar_t buf[256]{};
  _snwprintf_s(buf, _TRUNCATE,
               L"RelocateAfterMount: 未能稳定到 (%d,%d)，实际停在 (%d,%d)", x, y, now.left, now.top);
  mf::Log::Warn(buf);
  return false;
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
