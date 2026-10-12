// MacFolder · probe/ProbeDesktopLayer.cpp
// --probe-desktop-layer
// 设计-v4 §6.2 的 6 项实验，本实现按 v4 要求分两组输出：
//   A 组 · 机器可判（句柄/类名/父子/样式、SetParent 返回值、挂载后层级、Alt+Tab 间接判定、
//            任务栏相交判定、被最大化窗口包含判定）
//   B 组 · 人工可判（Win+D 隐藏/恢复、全屏独占遮挡/闪烁、多屏 150% 观感）
//            → 显式输出「未测（需人工）」，不得留空或写"通过"
//
// 硬约束遵守：不注入键鼠、不动他人窗口、探针小尺寸且自退。

#include <windows.h>

#include <shellapi.h>      // APPBARDATA / SHAppBarMessage（WIN32_LEAN_AND_MEAN 会排除）
#include <shellscalingapi.h>
#include <shlobj_core.h>

#include <string>
#include <vector>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/CoexistScan.h"
#include "probe/ShellDesktopLayer.h"
#include "ui/FolderWindow.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shcore.lib")

namespace mf {
namespace {

// 桌面层的发现逻辑已抽到 probe/ShellDesktopLayer.h（三支探针共用，避免各写一份而漂移）

void LogWindowBrief(std::wstring_view tag, const WindowInfo& wi) {
  wchar_t buf[512]{};
  _snwprintf_s(buf, _TRUNCATE, L"%s hwnd=%p cls=%s pid=%lu style=0x%08IX ex=0x%08IX rect=(%d,%d)-(%d,%d) vis=%d",
               std::wstring(tag).c_str(), (void*)wi.hwnd, wi.cls.c_str(), wi.pid,
               (UINT_PTR)wi.style, (UINT_PTR)wi.exStyle,
               wi.rect.left, wi.rect.top, wi.rect.right, wi.rect.bottom, wi.visible ? 1 : 0);
  mf::Log::Info(buf);
}

// 判断我们的窗口是否会出现在 Alt+Tab：枚举顶层可见窗口，看我们在不在里面
bool IsInTopLevelEnum(HWND hwnd) {
  struct Ctx { HWND target; bool found; } ctx{hwnd, false};
  struct Local {
    static BOOL CALLBACK Proc(HWND h, LPARAM lp) {
      auto* c = reinterpret_cast<Ctx*>(lp);
      if (h == c->target) { c->found = true; return FALSE; }
      return TRUE;
    }
  };
  EnumWindows(Local::Proc, reinterpret_cast<LPARAM>(&ctx));
  return ctx.found;
}

RECT TaskbarRect() {
  APPBARDATA abd{};
  abd.cbSize = sizeof(abd);
  RECT out{};
  if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd)) return abd.rc;
  return out;
}

bool RectsIntersect(const RECT& a, const RECT& b) {
  return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

}  // namespace

int RunProbeDesktopLayer() {
  mf::Log::Info(L"===== --probe-desktop-layer 开始 =====");

  // ---- 0) 共存进程记录（B1 卡片承诺的零额外工作量项，为 F19/F20 留数据）----
  //   纯只读（进程快照 + 窗口归属）；不打开进程句柄以外的任何操作、不注入、不干预。
  //   本项**只记录事实**，不做提示、不做降级 —— 那是 F19/F20（均缓议）。
  {
    CoexistReport cr = ScanCoexistTools();
    mf::Log::Info(L"--- 共存进程记录（F19/F20 预留数据；只读，不干预）---");
    {
      wchar_t buf[256]{};
      _snwprintf_s(buf, _TRUNCATE, L"扫描进程数=%d，枚举到 WorkerW=%d 个",
                   cr.procsScanned, cr.workerWsSeen);
      mf::Log::Info(buf);
    }
    if (cr.tools.empty()) {
      mf::Log::Info(L"已知同类桌面工具：未命中（注意：按进程名匹配，改名/绿色版会漏）");
    } else {
      for (auto& t : cr.tools) {
        wchar_t buf[512]{};
        _snwprintf_s(buf, _TRUNCATE, L"已知同类工具命中: %s (pid=%lu) —— %s",
                     t.exeName.c_str(), t.pid, t.why.c_str());
        mf::Log::Info(buf);
      }
    }
    if (cr.workerOwners.empty()) {
      mf::Log::Info(L"非 explorer 且拥有 WorkerW 的进程：无（桌面层未被第三方接管）");
    } else {
      for (auto& w : cr.workerOwners) {
        wchar_t buf[384]{};
        _snwprintf_s(buf, _TRUNCATE,
                     L"⚠ 非 explorer 进程拥有 WorkerW: %s (pid=%lu, 数量=%d) —— "
                     L"疑似第三方接管桌面层（经验判据，仅为线索）",
                     w.exeName.c_str(), w.pid, w.workerCount);
        mf::Log::Warn(buf);
      }
    }
    mf::Log::Info(L"注：此表按进程名匹配且不含 UWP（宿主 ApplicationFrameHost 会误报，见 KI-033）；"
                  L"命中≠冲突，是否真抢 Z 序需 B4 实测。");
  }

  // 1) 枚举 shell 窗口
  ShellDesktop sh = DiscoverShellDesktop();
  mf::Log::Info(sh.progman ? L"Progman: 找到" : L"Progman: 未找到");
  mf::Log::Info(std::wstring(L"WorkerW 数量: ") + std::to_wstring(sh.workerWs.size()));
  mf::Log::Info(sh.note);
  mf::Log::Info(sh.ok() ? L"挂载目标: 找到" : L"挂载目标: 未找到");
  if (sh.defView) LogWindowBrief(L"SHELLDLL_DefView", QueryWindow(sh.defView));
  if (sh.progman) LogWindowBrief(L"Progman", QueryWindow(sh.progman));
  for (size_t i = 0; i < sh.workerWs.size(); ++i) {
    LogWindowBrief((L"WorkerW[" + std::to_wstring(i) + L"]").c_str(), QueryWindow(sh.workerWs[i]));
  }

  // 2) 建一个 96×96 探测窗（尺寸小、自退）
  FolderWindow w;
  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  int x = work.left + 80;
  int y = work.top + 80;
  wchar_t wbuf[256]{};
  _snwprintf_s(wbuf, _TRUNCATE, L"probe-desktop-layer: 工作区=(%d,%d)-(%d,%d) 计划位置=(%d,%d)",
               work.left, work.top, work.right, work.bottom, x, y);
  mf::Log::Info(wbuf);
  if (!w.Create(GetModuleHandleW(nullptr), 80, 80)) {   // B1 排查：先用硬编码位置
    mf::Log::Error(L"probe-desktop-layer: 探测窗创建失败，退出");
    return 1;
  }

  LogWindowBrief(L"探测窗(挂载前)", QueryWindow(w.hwnd()));

  // ---- A 组 · 机器可判 ----
  mf::Log::Info(L"--- A 组（机器可判）---");

  // A1: Alt+Tab 间接判定（挂载前）
  bool inAltTabBefore = IsInTopLevelEnum(w.hwnd());
  mf::Log::Info(std::wstring(L"A1 挂载前位于顶层窗口枚举(≈Alt+Tab 候选): ") +
                (inAltTabBefore ? L"是" : L"否"));

  // A2: SetParent 尝试（L1）
  bool l1Ok = false;
  bool relocOk = false;
  DWORD setParentErr = 0;
  RECT rectBefore{};
  GetWindowRect(w.hwnd(), &rectBefore);
  if (sh.ok()) {
    HWND old = GetAncestor(w.hwnd(), GA_PARENT);
    l1Ok = MountToDesktopLayer(w.hwnd(), sh.mountTarget);
    if (l1Ok) {
      mf::Log::Info(std::wstring(L"A2 L1 SetParent 成功，旧父(GA_PARENT)=") + std::to_wstring((UINT_PTR)old));
      // ⚠ A2b（B1 复检新增，2026-10-12）：SetParent 会把窗口搬到 (0,0)，且 explorer 的
      //   异步布局晚于 SetParent 返回 —— 位置必须在**挂载返回之后**重新摆回并外部复核。
      //   原先探针没测这一项，于是"挂件停在用户放的位置"这个产品前提一直没被验证过。
      RECT raw{};
      GetWindowRect(w.hwnd(), &raw);
      {
        wchar_t b[320]{};
        _snwprintf_s(b, _TRUNCATE,
                     L"A2b 挂载后未复原时 rect=(%d,%d)-(%d,%d)（挂载前=(%d,%d)-(%d,%d)）",
                     raw.left, raw.top, raw.right, raw.bottom, rectBefore.left, rectBefore.top,
                     rectBefore.right, rectBefore.bottom);
        mf::Log::Info(b);
      }
      relocOk = RelocateAfterMount(w.hwnd(), rectBefore.left, rectBefore.top);
      RECT fixed{};
      GetWindowRect(w.hwnd(), &fixed);
      {
        wchar_t b[320]{};
        _snwprintf_s(b, _TRUNCATE, L"A2b 位置复原%s：目标=(%d,%d) 实际=(%d,%d)", relocOk ? L"成功" : L"失败",
                     rectBefore.left, rectBefore.top, fixed.left, fixed.top);
        if (relocOk) mf::Log::Info(b); else mf::Log::Warn(b);
      }
    } else {
      setParentErr = GetLastError();
      mf::Log::Error(std::wstring(L"A2 L1 SetParent 失败 err=") + mf::HrText(HRESULT_FROM_WIN32(setParentErr)));
    }
  } else {
    mf::Log::Warn(L"A2 L1 SetParent 跳过：未找到桌面层挂载目标");
  }

  if (l1Ok) {
    // A3: 挂载后层级
    WindowInfo after = QueryWindow(w.hwnd());
    LogWindowBrief(L"探测窗(挂载后)", after);
    HWND parent = GetParent(w.hwnd());
    HWND ancestor = GetAncestor(w.hwnd(), GA_PARENT);
    mf::Log::Info(std::wstring(L"A3 GetParent=") + std::to_wstring((UINT_PTR)parent) +
                  L" GetAncestor(GA_PARENT)=" + std::to_wstring((UINT_PTR)ancestor) +
                  L" 期望=" + std::to_wstring((UINT_PTR)sh.mountTarget) +
                  L"（挂到桌面层后 GetParent 可能返回 0，属正常；以 GetAncestor 为准）");
    mf::Log::Info(std::wstring(L"A3 exStyle 现为 0x") + std::to_wstring((UINT_PTR)after.exStyle) +
                  L"（WS_EX_TOOLWINDOW=0x" + std::to_wstring(WS_EX_TOOLWINDOW) + L"）");

    // A4: Alt+Tab 间接判定（挂载后）—— 成为 WorkerW 子窗口后应退出顶层枚举
    bool inAltTabAfter = IsInTopLevelEnum(w.hwnd());
    mf::Log::Info(std::wstring(L"A4 挂载后位于顶层窗口枚举(≈Alt+Tab 候选): ") +
                  (inAltTabAfter ? L"是（异常）" : L"否（符合预期）"));

    // A5: 任务栏相交判定
    RECT tb = TaskbarRect();
    RECT us = w.rect();
    bool hit = RectsIntersect(tb, us);
    wchar_t buf[256]{};
    _snwprintf_s(buf, _TRUNCATE, L"A5 任务栏=(%d,%d)-(%d,%d) 探测窗=(%d,%d)-(%d,%d) 相交=%s",
                 tb.left, tb.top, tb.right, tb.bottom, us.left, us.top, us.right, us.bottom,
                 hit ? L"是（仅说明位置压到任务栏，不代表占任务栏按钮）" : L"否");
    mf::Log::Info(buf);
    mf::Log::Info(L"A5 说明：挂载后本窗口已是 WorkerW 子窗口，不再产生任务栏按钮；"
                  L"相交只反映坐标位置，不是\"占任务栏\"的证据");

    // A6: 被最大化普通窗口包含判定 —— 我们只做几何比较，不开真窗口（避免打扰桌面）
    mf::Log::Info(L"A6 被最大化窗口覆盖：未自动开窗（避免打扰桌面），记为 B 组人工项");
  } else {
    mf::Log::Warn(L"A3–A6 跳过：L1 未挂载成功");
  }

  // ---- B 组 · 人工可判 ----
  mf::Log::Info(L"--- B 组（人工可判）---");
  mf::Log::Info(L"B1 Win+D（显示桌面）后是否随桌面一起隐藏/恢复：未测（需人工）");
  mf::Log::Info(L"B2 打开全屏独占应用后是否被遮挡或闪烁：未测（需人工）");
  mf::Log::Info(L"B3 多显示器 + 150% 缩放下观感与层级：未测（需人工；本机当前单屏）");

  // 3) 卸载并销毁（先解除父子关系再销毁，避免把桌面层留下孤儿）
  if (l1Ok) {
    UnmountFromDesktopLayer(w.hwnd());
    mf::Log::Info(L"已解除 SetParent（恢复为顶层）");
  }
  w.Destroy();
  mf::Log::Info(w.hwnd() ? L"探测窗销毁失败（句柄仍有效）" : L"探测窗已销毁");

  // 4) 结论行（便于 grep）
  mf::Log::Info(std::wstring(L"PROBE-DESKTOP-LAYER-RESULT l1=") + (l1Ok ? L"PASS" : L"FAIL") +
                L" mountTarget=" + (sh.ok() ? L"FOUND" : L"MISSING") +
                L" setParentErr=" + (setParentErr ? std::to_wstring(setParentErr) : L"0") +
                L" positionRestored=" + (l1Ok ? (relocOk ? L"PASS" : L"FAIL") : L"N/A"));
  mf::Log::Info(L"===== --probe-desktop-layer 结束 =====");
  return 0;
}

}  // namespace mf
