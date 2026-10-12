#include <windows.h>

#include <cstdio>
#include <string>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/ShellDesktopLayer.h"
#include "ui/FolderWindow.h"

using namespace mf;

// 复检夹具 test-mount
// 目的：B1 的 PROBE-DESKTOP-LAYER-RESULT l1=PASS 只证明了「SetParent 成功」。
//   但归档日志里窗口矩形在挂载前后从 (80,80)-(200,200) 变成了 (0,0)-(120,120) ——
//   即 96×96 挂件被搬到了桌面左上角。若属实，产品端「图标停在用户放的位置」这一前提
//   在挂载那一刻就被破坏，而 B1 从未验证过。本夹具把这个前提单独测出来。
int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);
  Log::Info(L"===== 复检夹具 test-mount 开始 =====");

  // ⚠ 必须先设 DPI 感知：上一版夹具漏了这步，进程被 DPI 虚拟化（1920→1536），
  //   导致"摆回后 Δ=(-60,-48)"是夹具假象而非产品缺陷。产品端 main.cpp 是设了的。
  EnablePerMonitorDpiAwareness();

  ShellDesktop sh = DiscoverShellDesktop();
  Log::Info(sh.note);
  Log::Info(sh.ok() ? L"挂载目标: 找到" : L"挂载目标: 未找到");

  FolderWindow w;
  if (!w.Create(GetModuleHandleW(nullptr), 300, 240)) {
    Log::Error(L"挂件创建失败");
    Log::Shutdown();
    return 0;
  }
  Sleep(300);

  auto Report = [&](const wchar_t* tag) {
    RECT wr{};
    GetWindowRect(w.hwnd(), &wr);
    RECT cr{};
    GetClientRect(w.hwnd(), &cr);
    POINT c0{cr.left, cr.top};
    ClientToScreen(w.hwnd(), &c0);
    HWND parent = GetParent(w.hwnd());
    HWND anc = GetAncestor(w.hwnd(), GA_PARENT);
    wchar_t buf[512]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"%-10s GetWindowRect=(%d,%d)-(%d,%d)  ClientToScreen(0,0)=(%d,%d)  "
                 L"GetParent=%p GA_PARENT=%p",
                 tag, wr.left, wr.top, wr.right, wr.bottom, c0.x, c0.y, (void*)parent, (void*)anc);
    Log::Info(buf);
    return RECT{wr.left, wr.top, wr.right, wr.bottom};
  };

  RECT before = Report(L"挂载前");
  RECT work = WorkAreaForPoint(POINT{300, 240});
  {
    wchar_t buf[320]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"请求位置=(300,240)  实际=(%d,%d)  工作区=(%d,%d)-(%d,%d)",
                 before.left, before.top, work.left, work.top, work.right, work.bottom);
    Log::Info(buf);
  }

  bool mounted = false;
  if (sh.ok()) {
    mounted = MountToDesktopLayer(w.hwnd(), sh.mountTarget);
    Sleep(600);
    Log::Info(mounted ? L"挂载结果: SetParent 成功" : L"挂载结果: SetParent 失败");
  }
  RECT after = Report(L"挂载后");

  int dx = after.left - before.left, dy = after.top - before.top;
  {
    wchar_t buf[400]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"★ 位移 = (%d,%d)   挂载前左上=(%d,%d)  挂载后左上=(%d,%d)",
                 dx, dy, before.left, before.top, after.left, after.top);
    Log::Info(buf);
  }
  if (dx != 0 || dy != 0) {
    Log::Warn(L"★ 判定：挂载到桌面层后窗口**不再停在原位置** —— "
              L"产品端「图标停在用户放的位置」的隐含前提在 SetParent 时被破坏；"
              L"B1 的 l1=PASS 未覆盖此项。B4 必须在挂载后重新 SetWindowPos 回目标坐标。");
    // 验证修复方向是否可行：挂载后主动摆回去
    SetWindowPos(w.hwnd(), nullptr, before.left, before.top, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Sleep(400);
    RECT fixed = Report(L"摆回后");
    wchar_t buf[300]{};
    _snwprintf_s(buf, _TRUNCATE, L"   摆回后是否到位 = %s（Δ=(%d,%d)）",
                 (fixed.left == before.left && fixed.top == before.top) ? L"是" : L"否",
                 fixed.left - before.left, fixed.top - before.top);
    Log::Info(buf);
  } else {
    Log::Info(L"判定：挂载后窗口位置未变（前提成立）");
  }

  if (mounted) UnmountFromDesktopLayer(w.hwnd());
  w.Destroy();
  Log::Info(L"===== 复检夹具 test-mount 结束 =====");
  Log::Shutdown();
  return 0;
}
