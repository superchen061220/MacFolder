#include "probe/Probes.h"

#include <windows.h>

#include <string>
#include <vector>

#include "capture/CaptureService.h"
#include "shell/IconService.h"
#include "common/Log.h"
#include "common/Util.h"
#include "ui/FolderWindow.h"
#include "ui/LayoutEngine.h"
#include "ui/Renderer.h"
#include "config/ConfigStore.h"
#include "common/Dpi.h"

namespace mf {

// B7a-2 复检用：用**真实抓帧服务 + 真实渲染器**出一帧 PNG（不依赖屏幕 Z 序）。
//   输出：<dir>\widget-backdrop.png / widget-nobackdrop.png
int RunDumpWidget(const std::wstring& outDir) {
  const std::wstring dir = outDir.empty() ? L"dump-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);

  CaptureService svc;
  std::wstring err;
  if (!svc.Start(CaptureService::Options{}, &err)) {
    Log::Error(L"dump-widget: 抓帧服务启动失败 " + err);
    return 2;
  }

  FolderWindow w;
  if (!w.Create(GetModuleHandleW(nullptr), 700, 820)) {
    Log::Error(L"dump-widget: 窗口创建失败");
    svc.Stop();
    return 2;
  }
  ShowWindow(w.hwnd(), SW_HIDE);   // 只出图，不打扰桌面
  w.SetCaptureService(&svc);
  w.SetGrid(GridSpec{3, 3});
  // 真实图标（与产品同一条解析路径）；缓存放临时目录，不污染用户配置
  auto icons = std::make_unique<IconService>(mf::ConfigStore::DefaultRoot() + L"\\icons");
  const UINT dpi = mf::DpiForWindow(w.hwnd());
  const int dim = mf::DipToPx(48, dpi) * 2;
  IconService* iconsRaw = icons.get();
  w.SetIconResolver([iconsRaw, dim](const std::wstring& path) -> std::wstring {
    if (!iconsRaw) return std::wstring();
    IconResult r = iconsRaw->GetPng(path, dim);
    return r.ok ? r.pngPath : std::wstring();
  });

  std::vector<FolderWindow::Item> items;
  const wchar_t* names[] = {L"记事本", L"命令提示符", L"字符映射表", L"注册表编辑器", L"资源管理器",
                            L"DirectX", L"画图", L"计算器", L"设置"};
  const wchar_t* paths[] = {
      L"C:\\Windows\\System32\\notepad.exe",   L"C:\\Windows\\System32\\cmd.exe",
      L"C:\\Windows\\System32\\charmap.exe",   L"C:\\Windows\\System32\\regedit.exe",
      L"C:\\Windows\\explorer.exe",            L"C:\\Windows\\System32\\dxdiag.exe",
      L"C:\\Windows\\System32\\mspaint.exe",   L"C:\\Windows\\System32\\calc.exe",
      L"C:\\Windows\\System32\\control.exe"};
  for (int i = 0; i < 9; ++i) {
    FolderWindow::Item it;
    it.name = names[i];
    it.entryPath = paths[i];
    items.push_back(std::move(it));
  }
  w.SetItems(std::move(items));

  w.SetExpanded(true);
  for (int i = 0; i < 800 && w.animating(); ++i) {
    w.TickAnimation();
    Sleep(1);
  }
  Sleep(700);   // 等背板帧（帧泵 + 材质）

  RenderSurface withBd;
  const bool ok1 = w.RenderToSurface(1.0, &withBd);
  if (ok1) Renderer::SavePng(dir + L"\\widget-backdrop.png", withBd);
  Log::Info(L"dump-widget: backdrop 帧 " + std::to_wstring(withBd.w) + L"x" +
            std::to_wstring(withBd.h) + L" ok=" + std::to_wstring(ok1 ? 1 : 0));

  // 对照：拿掉抓帧服务（走保底材质）
  w.SetCaptureService(nullptr);
  RenderSurface noBd;
  const bool ok2 = w.RenderToSurface(1.0, &noBd);
  if (ok2) Renderer::SavePng(dir + L"\\widget-nobackdrop.png", noBd);
  Log::Info(L"dump-widget: 对照帧 ok=" + std::to_wstring(ok2 ? 1 : 0) + L" 输出=" + dir);

  w.Destroy();
  svc.Stop();
  return (ok1 && ok2) ? 0 : 2;
}

}  // namespace mf
