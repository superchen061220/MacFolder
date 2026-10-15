// MacFolder · ui/DesktopGrid.cpp
// B4i 切片 2：只读查询桌面图标网格步长。全部理由与约束见头文件。
#include "ui/DesktopGrid.h"

#include <commctrl.h>   // LVM_GETITEMSPACING

#include <string>

#include "common/Log.h"

namespace mf {
namespace {

// ---- 句柄发现链（只读查找，不创建/不挂载任何窗口）----
// 与 probe/ShellDesktopLayer.cpp 共享同一套"Win11 24H2+ 结构知识"，但**只读**：
//   Progman → SHELLDLL_DefView → SysListView32（新版）
//   失败则遍历顶层 WorkerW 找含 SHELLDLL_DefView 的那个（旧版结构兜底）
// ⚠ 刻意**不发** 0x052C（WM_SPAWN_WORKERW）：B1 实测每发一次就可能新建一个 WorkerW，
//   循环发送累积出 300 个。桌面网格查询**没有理由去改变系统状态**。
constexpr wchar_t kDefViewClass[] = L"SHELLDLL_DefView";
constexpr wchar_t kListViewClass[] = L"SysListView32";
constexpr wchar_t kWorkerWClass[] = L"WorkerW";

struct FindCtx {
  HWND listView = nullptr;
};

BOOL CALLBACK EnumWorkerWForListProc(HWND hwnd, LPARAM lp) {
  auto* ctx = reinterpret_cast<FindCtx*>(lp);
  wchar_t cls[256]{};
  if (!GetClassNameW(hwnd, cls, 256)) return TRUE;
  if (wcscmp(cls, kWorkerWClass) != 0) return TRUE;
  HWND dv = FindWindowExW(hwnd, nullptr, kDefViewClass, nullptr);
  if (!dv) return TRUE;
  HWND lv = FindWindowExW(dv, nullptr, kListViewClass, nullptr);
  if (lv) {
    ctx->listView = lv;
    return FALSE;   // 找到即停
  }
  return TRUE;
}

HWND FindDesktopListView() {
  // 主路径：Progman → SHELLDLL_DefView → SysListView32
  HWND progman = FindWindowW(L"Progman", L"Program Manager");
  if (progman) {
    HWND dv = FindWindowExW(progman, nullptr, kDefViewClass, nullptr);
    if (dv) {
      HWND lv = FindWindowExW(dv, nullptr, kListViewClass, nullptr);
      if (lv) return lv;
    }
  }
  // 兜底：遍历顶层 WorkerW
  FindCtx ctx;
  EnumWindows(EnumWorkerWForListProc, reinterpret_cast<LPARAM>(&ctx));
  return ctx.listView;
}

// 主屏 DPI：查询到的 px 值先折成 DIP 用的基准。
//   为什么用主屏：LVM_GETITEMSPACING 返回的是**桌面所在屏**的物理格宽，
//   而桌面视图本身总是在主屏上（多屏时副屏没有独立桌面图标网格）。
UINT PrimaryDpiForNormalize() {
  HDC hdc = GetDC(nullptr);
  if (!hdc) return 96;
  // GetDeviceCaps(LOGPIXELSX) 在**非 DPI 感知**进程里会被系统虚拟化，
  //   但本进程在 main 里已 EnablePerMonitorDpiAwareness ⇒ 拿到真实值。
  const int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
  ReleaseDC(nullptr, hdc);
  if (dpi <= 0) return 96;
  return (UINT)dpi;
}

// ---- 进程内缓存 ----
// 桌面网格极少变（用户改桌面图标大小/间距才变）⇒ 缓存一次，避免每次拖动都跨进程 SendMessage。
struct Cache {
  bool valid = false;
  int cx = 0;
  int cy = 0;
  bool fromShell = false;
  UINT dpi = 0;
};
Cache g_cache;

// 测试注入（-1 表示未注入）
int g_testCx = -1;
int g_testCy = -1;
int g_testFromShell = -1;

}  // namespace

int GridDipToPx(int dip, UINT dpi) {
  const double v = dip * (double)dpi / 96.0;
  return (int)(v + (v >= 0 ? 0.5 : -0.5));
}

GridStep FallbackStepForDpi(UINT dpi) {
  GridStep s;
  s.cx = GridDipToPx(kFallbackStepDip, dpi);
  s.cy = GridDipToPx(kFallbackStepDip, dpi);
  s.fromShell = false;
  return s;
}

void InvalidateDesktopGridCache() { g_cache = Cache{}; }

void SetDesktopGridForTest(int cx, int cy, bool fromShell) {
  g_testCx = cx;
  g_testCy = cy;
  g_testFromShell = fromShell ? 1 : 0;
  g_cache = Cache{};
}

bool QueryDesktopIconSpacing(UINT dpi, GridStep* out) {
  if (!out) return false;

  // ---- 测试注入优先（探针用：让回退分支与"格点对齐"分支都可判定）----
  if (g_testCx >= 0 && g_testCy >= 0) {
    out->cx = g_testCx;
    out->cy = g_testCy;
    out->fromShell = (g_testFromShell == 1);
    return out->fromShell;
  }

  // ---- 缓存命中（键含 dpi，因为归一化结果依赖 dpi）----
  if (g_cache.valid && g_cache.dpi == dpi) {
    out->cx = g_cache.cx;
    out->cy = g_cache.cy;
    out->fromShell = g_cache.fromShell;
    return out->fromShell;
  }

  // ---- 只读查询 ----
  HWND lv = FindDesktopListView();
  if (!lv) {
    Log::Warn(L"DesktopGrid: 找不到桌面 SysListView32（explorer 重启中/第三方 shell）→ 回退固定步长");
    *out = FallbackStepForDpi(dpi);
    g_cache = Cache{true, out->cx, out->cy, false, dpi};
    return false;
  }

  // ⚠ 必须带超时：explorer 忙时无超时的跨进程 SendMessage 会把本进程永久挂死（B4i §R5）
  // ⚠ 第 7 参是 `PDWORD_PTR`（不是 DWORD*）—— 实测 C2664 后按 winuser.h:3762 的签名改。
  //   `LVM_GETITEMSPACING` 的返回值低 16 位 = cx、高 16 位 = cy（都是物理像素）。
  DWORD_PTR spacing = 0;
  const LRESULT ok = SendMessageTimeoutW(lv, LVM_GETITEMSPACING, FALSE, 0,
                                         SMTO_ABORTIFHUNG | SMTO_NORMAL, 200, &spacing);
  if (ok == 0) {
    Log::Warn(L"DesktopGrid: LVM_GETITEMSPACING 超时或无响应 → 回退固定步长");
    *out = FallbackStepForDpi(dpi);
    g_cache = Cache{true, out->cx, out->cy, false, dpi};
    return false;
  }

  const int cxPx = (int)LOWORD((DWORD_PTR)spacing);
  const int cyPx = (int)HIWORD((DWORD_PTR)spacing);
  if (cxPx <= 0 || cyPx <= 0) {
    Log::Warn(L"DesktopGrid: LVM_GETITEMSPACING 返回非法值 " + std::to_wstring(cxPx) + L"x" +
              std::to_wstring(cyPx) + L" → 回退固定步长");
    *out = FallbackStepForDpi(dpi);
    g_cache = Cache{true, out->cx, out->cy, false, dpi};
    return false;
  }

  // ---- DPI 归一（B4i §S2 第 4 点）----
  //   Shell 给的是**桌面屏物理像素**；先折成 DIP，再按目标屏 dpi 换回 px。
  //   单屏且 dpi 相同 ⇒ 归一前后等值（不能因此省掉这一步：多屏不同 DPI 时会错）。
  const UINT baseDpi = PrimaryDpiForNormalize();
  const double cxDip = (double)cxPx * 96.0 / (double)baseDpi;
  const double cyDip = (double)cyPx * 96.0 / (double)baseDpi;
  const int cxOut = GridDipToPx((int)(cxDip + 0.5), dpi);
  const int cyOut = GridDipToPx((int)(cyDip + 0.5), dpi);

  out->cx = (cxOut > 0) ? cxOut : cxPx;
  out->cy = (cyOut > 0) ? cyOut : cyPx;
  out->fromShell = true;
  g_cache = Cache{true, out->cx, out->cy, true, dpi};

  Log::Info(L"DesktopGrid: 实测步长 px=" + std::to_wstring(cxPx) + L"x" + std::to_wstring(cyPx) +
            L" baseDpi=" + std::to_wstring(baseDpi) + L" → 归一到 dpi=" + std::to_wstring(dpi) +
            L" 得 " + std::to_wstring(out->cx) + L"x" + std::to_wstring(out->cy));
  return true;
}

}  // namespace mf
