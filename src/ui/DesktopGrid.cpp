// MacFolder · ui/DesktopGrid.cpp
// B4i 切片 2：只读查询桌面图标网格步长。全部理由与约束见头文件。
#include "ui/DesktopGrid.h"

#include <commctrl.h>   // LVM_GETITEMSPACING
#include <winreg.h>     // B4k：IconSize 只读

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
  ULONGLONG failRetryAtTick = 0;
};
Cache g_cache;
struct GCache { bool valid = false; int px = 0; bool fromReg = false; UINT dpi = 0; };
GCache g_gcache;

// 测试注入（-1 表示未注入）
int g_testCx = -1;
int g_testCy = -1;
int g_testFromShell = -1;
int g_testGraphicSpec = -1;   // B4k：图形规格值注入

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

void InvalidateDesktopGridCache() {
  g_cache = {};
  g_gcache = {};
}

void SetDesktopGridForTest(int cx, int cy, bool fromShell) {
  g_testCx = cx;
  g_testCy = cy;
  g_testFromShell = fromShell ? 1 : 0;
  g_cache = Cache{};
}

// B4k：图形规格值注入（-1 = 取消；同时清缓存让下一次查询走注入分支）
void SetDesktopIconGraphicForTest(int specPx) {
  g_testGraphicSpec = specPx;
  g_gcache = {};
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

  // Explorer 暂不可用时共享短冷却，回退步长仍按当前窗口 DPI 计算。
  if (GetTickCount64() < g_cache.failRetryAtTick) {
    *out = FallbackStepForDpi(dpi);
    return false;
  }
  const auto fallback = [dpi, out] {
    g_cache = {};
    g_cache.failRetryAtTick = GetTickCount64() + 2000;
    *out = FallbackStepForDpi(dpi);
    return false;
  };

  // ---- 只读查询 ----
  HWND lv = FindDesktopListView();
  if (!lv) {
    Log::Warn(L"DesktopGrid: 找不到桌面 SysListView32（explorer 重启中/第三方 shell）→ 回退固定步长");
    return fallback();
  }

  // ⚠ 必须带超时：explorer 忙时无超时的跨进程 SendMessage 会把本进程永久挂死（B4i §R5）
  // ⚠ 第 7 参是 `PDWORD_PTR`（不是 DWORD*）—— 实测 C2664 后按 winuser.h:3762 的签名改。
  //   `LVM_GETITEMSPACING` 的返回值低 16 位 = cx、高 16 位 = cy（都是物理像素）。
  DWORD_PTR spacing = 0;
  const LRESULT ok = SendMessageTimeoutW(lv, LVM_GETITEMSPACING, FALSE, 0,
                                         SMTO_ABORTIFHUNG | SMTO_NORMAL, 200, &spacing);
  if (ok == 0) {
    Log::Warn(L"DesktopGrid: LVM_GETITEMSPACING 超时或无响应 → 回退固定步长");
    return fallback();
  }

  const int cxPx = (int)LOWORD((DWORD_PTR)spacing);
  const int cyPx = (int)HIWORD((DWORD_PTR)spacing);
  if (cxPx <= 0 || cyPx <= 0) {
    Log::Warn(L"DesktopGrid: LVM_GETITEMSPACING 返回非法值 " + std::to_wstring(cxPx) + L"x" +
              std::to_wstring(cyPx) + L" → 回退固定步长");
    return fallback();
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

// ---- B4j（用户需求）：挂件收起态尺寸 = 桌面图标格口 ----
// 复用 QueryDesktopIconSpacing 的整条链路（发现/超时/缓存/DPI 归一/回退），
//   取**横纵步长的较小者**做正方形边长：
//   · 挂件是正方块，而格口横纵不等（本机 95×128 —— 纵向含名称行）；
//   · 取 min 保证「与相邻两个方向的格线都对齐」且不越过任何一格的边界；
//   · 不取 max：那会纵向越入下一格的名称行空间，视觉上"压住"下方图标。
bool QueryWidgetIconSizePx(UINT dpi, int* outPx, bool* fromShell) {
  GridStep step{};
  const bool ok = QueryDesktopIconSpacing(dpi, &step);
  int px = 0;
  if (ok && step.cx > 0 && step.cy > 0) {
    px = (step.cx <= step.cy) ? step.cx : step.cy;
  } else {
    // 回退 = 旧契约 96 DIP（FallbackStepForDpi 也是这个口径，但这里必须显式写，
    //   因为 step 可能是"真查到但非法"的形态，不能直接信 step）
    px = GridDipToPx(kFallbackStepDip, dpi);
  }
  if (outPx) *outPx = px;
  if (fromShell) *fromShell = ok;
  Log::Info(L"DesktopGrid: 挂件格口尺寸 px=" + std::to_wstring(px) +
            L" fromShell=" + (ok ? L"1" : L"0") + L" (dpi=" + std::to_wstring(dpi) + L")");
  return ok;
}

// ---- B4k（D23）：挂件块 = 桌面图标图形尺寸（注册表 IconSize 只读）----
// 实现要点：
//   · 值域白名单 {16,32,48,96}：注册表出现别的值（用户改过组策略/第三方工具）时不猜，
//     回退 48 —— "可判定"优先于"尽量兼容"。
//   · 缓存按 DPI 匹配，资源管理器重启或显示配置变化时与网格步长一起失效。
//   · 只读：RegGetValueW 一次，不开写句柄、不 hook。
bool QueryDesktopIconGraphicSizePx(UINT dpi, int* outPx, bool* fromRegistry) {
  // 测试注入优先（探针确定性）：-1 = 未注入
  if (g_testGraphicSpec >= 0) {
    const int px = GridDipToPx(g_testGraphicSpec, dpi);
    if (outPx) *outPx = px;
    if (fromRegistry) *fromRegistry = true;
    return true;
  }

  if (g_gcache.valid && g_gcache.dpi == dpi) {
    if (outPx) *outPx = g_gcache.px;
    if (fromRegistry) *fromRegistry = g_gcache.fromReg;
    return g_gcache.fromReg;
  }

  int specPx = 48;            // 回退：桌面"中等图标"默认 48 px@96dpi
  bool ok = false;
  DWORD v = 0;
  DWORD sz = sizeof(v);
  LSTATUS st = RegGetValueW(HKEY_CURRENT_USER,
                            L"Software\\Microsoft\\Windows\\Shell\\Bags\\1\\Desktop",
                            L"IconSize", RRF_RT_REG_DWORD, nullptr, &v, &sz);
  if (st == ERROR_SUCCESS && sz == sizeof(v)) {
    const bool known = (v == 16 || v == 32 || v == 48 || v == 96);
    if (known) {
      specPx = (int)v;
      ok = true;
    } else {
      Log::Warn(L"DesktopGrid: IconSize 注册表值 " + std::to_wstring((unsigned)v) +
                L" 不在已知档位 {16,32,48,96} → 回退 48");
    }
  } else {
    Log::Warn(L"DesktopGrid: 读 IconSize 失败 (st=" + std::to_wstring((long)st) +
              L") → 回退 48（桌面图标图形默认）");
  }

  const int px = GridDipToPx(specPx, dpi);
  g_gcache = GCache{true, px, ok, dpi};
  if (outPx) *outPx = px;
  if (fromRegistry) *fromRegistry = ok;
  Log::Info(L"DesktopGrid: 挂件图形尺寸 px=" + std::to_wstring(px) +
            L" fromRegistry=" + (ok ? L"1" : L"0") +
            L" (spec=" + std::to_wstring(specPx) + L"@96 dpi=" + std::to_wstring(dpi) + L")");
  return ok;
}

}  // namespace mf
