#include <windows.h>

#include <cstdio>
#include <string>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/ShellDesktopLayer.h"
#include "ui/FolderWindow.h"

using namespace mf;

static void Sample(FolderWindow& w, const wchar_t* tag, double t) {
  RECT r{};
  GetWindowRect(w.hwnd(), &r);
  wchar_t buf[256]{};
  _snwprintf_s(buf, _TRUNCATE, L"  t=%-6.0fms %-22s rect=(%d,%d)-(%d,%d)  gotoxy=%s", t, tag, r.left,
               r.top, r.right, r.bottom,
               (r.left == 300 && r.top == 240) ? L"OK" : L"偏离");
  Log::Info(buf);
}

int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);
  Log::Info(L"===== 复检夹具 test-settle 开始 =====");
  Log::Info(L"目的：MountToDesktopLayer 内部的「摆回」是否被异步覆盖？需要等多久才稳定？");

  EnablePerMonitorDpiAwareness();

  ShellDesktop sh = DiscoverShellDesktop();
  if (!sh.ok()) {
    Log::Error(L"无挂载目标");
    Log::Shutdown();
    return 0;
  }

  FolderWindow w;
  if (!w.Create(GetModuleHandleW(nullptr), 300, 240)) {
    Log::Error(L"挂件创建失败");
    Log::Shutdown();
    return 0;
  }
  Sleep(300);
  Log::Info(L"--- 挂载前基线 ---");
  Sample(w, L"baseline", 0);

  Log::Info(L"--- 调用 MountToDesktopLayer（内部会摆回一次）---");
  bool m = MountToDesktopLayer(w.hwnd(), sh.mountTarget);
  Log::Info(m ? L"MountToDesktopLayer 返回 true" : L"MountToDesktopLayer 返回 false");

  const double marks[] = {0, 50, 150, 400, 800, 1500};
  double prev = 0;
  Log::Info(L"--- 挂载后的位置时间线 ---");
  for (double t : marks) {
    Sleep((DWORD)(t - prev));
    prev = t;
    Sample(w, L"挂载后(内部已摆回)", t);
  }

  Log::Info(L"--- 此时再显式摆回一次，看是否稳定 ---");
  SetWindowPos(w.hwnd(), nullptr, 300, 240, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  prev = 0;
  for (double t : marks) {
    Sleep((DWORD)(t - prev));
    prev = t;
    Sample(w, L"显式摆回后", t);
  }

  UnmountFromDesktopLayer(w.hwnd());
  w.Destroy();
  Log::Info(L"===== 复检夹具 test-settle 结束 =====");
  Log::Shutdown();
  return 0;
}
