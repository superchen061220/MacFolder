// MacFolder · src/main.cpp
// B1 入口：
//   ① 解析命令行（--probe-* 走探针，跑完即退；否则进托盘常驻）
//   ② 初始化日志 / DPI / 单实例 / 配置 / 托盘 / 挂件窗口
//   ③ 消息循环
//
// 探针全部是「程序内 API 驱动」，不注入真实键鼠（设计-v4 附录 C）。

#include <windows.h>

#include <shellapi.h>

#include <string>

#include "app/SingleInstance.h"
#include "app/TrayHost.h"
#include "common/CmdLine.h"
#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "config/ConfigStore.h"
#include "probe/Probes.h"
#include "ui/FolderWindow.h"

#pragma comment(lib, "shell32.lib")

constexpr UINT WM_TRAY = WM_APP + 1;

mf::FolderWindow* g_widget = nullptr;
mf::TrayHost* g_tray = nullptr;
bool g_running = true;

std::wstring LogDirForApp() {
  // 日志与配置同根（%APPDATA%\MacFolder\），便于排障时对齐
  return mf::ConfigStore::DefaultRoot();
}

void HandleTrayCommand(UINT cmd) {
  switch (cmd) {
    case mf::TrayHost::kMenuExit:
      mf::Log::Info(L"托盘: 退出");
      g_running = false;
      PostQuitMessage(0);
      break;
    case mf::TrayHost::kMenuShowAll:
    case mf::TrayHost::kMenuHideAll:
      mf::Log::Info(L"托盘: 显示/隐藏（B1 占位，多文件夹管理归 B6）");
      break;
    default:
      break;
  }
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_TRAY: {
      if (LOWORD(lp) == WM_RBUTTONUP && g_tray) {
        POINT pt{};
        GetCursorPos(&pt);   // 读光标位置不算注入输入（附录 C 禁的是 SendInput 一类）
        g_tray->ShowMenu(pt, HandleTrayCommand);
      }
      return 0;
    }
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

int RunApp() {
  HINSTANCE hInst = GetModuleHandleW(nullptr);

  // 单实例：第二个实例把指令转给首实例后自己退出
  if (mf::SingleInstance::Acquire() == mf::SingleInstance::Role::Secondary) {
    mf::Log::Info(L"已是运行中的实例 → 转发指令并退出");
    mf::SingleInstance::SendToPrimary(L"show");
    return 0;
  }

  // 配置（B1：只有 positions 最小配置）
  mf::ConfigStore store;
  std::wstring err;
  if (!store.Load(&err)) {
    mf::Log::Error(L"配置载入失败，用默认继续: " + err);
    store = mf::ConfigStore{};
  }

  // 挂件窗口（先创建，再恢复到存档位置）
  // B1 实测教训：RestorePosition 内部依赖 hwnd_，必须在 Create 之后调用；
  //   之前把它放在 Create 之前，导致"恢复位置"整条路径静默失效（且退出时存成 0,0）。
  mf::FolderWindow widget;
  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  int x = work.left + 200;
  int y = work.top + 200;
  if (!widget.Create(hInst, x, y)) {
    mf::Log::Error(L"挂件窗口创建失败");
    return 1;
  }
  if (!store.cfg.positions.empty()) {
    widget.RestorePosition(store);
  }
  g_widget = &widget;

  // 托盘（用一个隐藏消息窗口承载回调）
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = TrayWndProc;
  wc.hInstance = hInst;
  wc.lpszClassName = L"MacFolder.TrayHost";
  RegisterClassExW(&wc);
  HWND trayWnd = CreateWindowExW(0, L"MacFolder.TrayHost", L"MacFolder", 0, 0, 0, 0, 0,
                                 nullptr, nullptr, hInst, nullptr);

  mf::TrayHost tray;
  tray.Create(trayWnd, WM_TRAY, nullptr, L"MacFolder 程序文件夹");
  g_tray = &tray;

  mf::SingleInstance::StartServer([](std::wstring cmd) {
    mf::Log::Info(L"收到管道指令: " + cmd);
    // B1 只记录；"show"/"hide" 的具体行为归 B6（多文件夹管理）
  });

  mf::Log::Info(L"MacFolder 已启动（B1 骨架），进入消息循环");
  MSG msg{};
  while (g_running && GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  // 退出前落盘位置
  widget.SavePosition(&store);
  if (!store.SaveAtomic(&err)) {
    mf::Log::Error(L"位置落盘失败: " + err);
  }
  tray.Remove();
  widget.Destroy();
  mf::Log::Info(L"MacFolder 退出");
  return 0;
}

namespace {

}  // namespace

int wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR lpCmdLine, _In_ int) {
  mf::LogConfig lc;
  lc.alsoStdout = true;
  lc.dir = LogDirForApp();
  mf::Log::Init(lc);

  mf::CmdLine cl = mf::CmdLine::Parse(lpCmdLine ? lpCmdLine : L"");

  // DPI 感知必须在创建任何窗口之前（设计-v4 §5.1）
  mf::EnablePerMonitorDpiAwareness();

  int rc = 0;
  if (cl.Has(L"probe-desktop-layer")) {
    rc = mf::RunProbeDesktopLayer();
  } else if (cl.Has(L"probe-duplication")) {
    rc = mf::RunProbeDuplication();
  } else if (cl.Has(L"probe-dwm-backdrop")) {
    rc = mf::RunProbeDwmBackdrop();
  } else if (cl.Has(L"probe-glass-chain")) {
    rc = mf::RunProbeGlassChain();
  } else if (cl.Has(L"help")) {
    mf::Log::Info(L"MacFolder B1 探针开关：");
    mf::Log::Info(L"  --probe-desktop-layer   桌面层 Z 序实验（A 组机器可判 / B 组人工）");
    mf::Log::Info(L"  --probe-duplication     DXGI 桌面复制 + WDA 自反馈 A/B 对照");
    mf::Log::Info(L"  --probe-dwm-backdrop    DWM backdrop 在桌面层是否生效（A/B 对照）");
    mf::Log::Info(L"  --probe-glass-chain     D2D 效果链三尺寸计时");
    mf::Log::Info(L"  --version               版本信息");
  } else if (cl.Has(L"version")) {
    mf::Log::Info(L"MacFolder B1 (schema 2 minimal) build 0.1.0");
  } else {
    rc = RunApp();
  }

  mf::Log::Shutdown();
  return rc;
}
