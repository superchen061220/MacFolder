#include "probe/Probes.h"
#include "probe/ShotCapture.h"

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
  if (!w.Create(GetModuleHandleW(nullptr), 120, 120)) {   // G4：左上空白区（实拍对照）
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
  // 展开**起点**：p≤0.02 走的是收起趟（blockPass）。D66 起那里也画玻璃贴图，
  //   若漏了，"静止是玻璃、展开头两帧是旧深色瓦片"就会在起点闪一下。
  if (w.animating()) {
    w.TickAnimation();
    RenderSurface head;
    if (w.RenderToSurface(0.02, &head)) {
      Renderer::SavePng(dir + L"\\widget-expand-head.png", head);
      Log::Info(L"dump-widget: 展开起点帧 " + std::to_wstring(head.w) + L"x" +
                std::to_wstring(head.h));
    }
  }
  for (int i = 0; i < 800 && w.animating(); ++i) {
    w.TickAnimation();
    Sleep(1);
  }
  Sleep(700);   // 等背板帧（帧泵 + 材质）

  // G4 验证：**实拍真实窗口**（GPU 玻璃 visual 只存在于实屏合成，RenderToSurface 不含）
  {
    // D74：产品不再设置 WDA；这里也**不要**再临时关闭/恢复自排除（否则本文件会
    //   重新引入“某些状态下窗口拍不到”的副作用）。
    // D74 取证（2026-10-25）：窗口此前是 SW_HIDE，BitBlt 拍到的是桌面而不是面板。
    //   实拍前显示它，拍完再隐藏；这同时验证“窗口确实能被普通屏幕抓取拍到”。
    ShowWindow(w.hwnd(), SW_SHOWNOACTIVATE);
    // 实拍前提顶：探针窗口无 TOPMOST，会被其他前台窗口盖住（实测拍到的是盖窗者）
    SetWindowPos(w.hwnd(), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Sleep(200);   // 等 DWM 合成
    const RECT wr = w.rect();
    const int cwx = wr.right - wr.left, cwy = wr.bottom - wr.top;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = cwx;
    bi.bmiHeader.biHeight = -cwy;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old0 = SelectObject(mem, dib);
    BitBlt(mem, 0, 0, cwx, cwy, screen, wr.left, wr.top, SRCCOPY);
    SelectObject(mem, old0);
    std::vector<unsigned char> sb((size_t)cwx * cwy * 4);
    memcpy(sb.data(), bits, sb.size());
    DeleteDC(mem);
    DeleteObject(dib);
    ReleaseDC(nullptr, screen);
    ShowWindow(w.hwnd(), SW_HIDE);
    SetWindowPos(w.hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    // BitBlt 出的是不透明 BGRA（alpha=0）——补 alpha=255 后落盘
    for (size_t i = 3; i < sb.size(); i += 4) sb[i] = 255;
    std::wstring se;
    if (mf::WriteBgraToPng(sb, cwx, cwy, dir + L"\\live-glass.png", &se)) {
      Log::Info(L"dump-widget: 实拍窗口 " + std::to_wstring(cwx) + L"x" + std::to_wstring(cwy) +
                L" ok=1（GPU 玻璃层验证，BitBlt）");
    } else {
      Log::Warn(L"dump-widget: 实拍落盘失败 " + se);
    }
  }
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

  // ---- D66（2026-10-22）：收起端两帧，用来判"由透变不透"有没有消掉 ----
  //   user 实测截图：展开是透明玻璃、收起后整块不透明。修法（块也走 ComposeGlass）是否成立，
  //   只能靠这两帧对比：`collapse-tail` = 形变末段（仍是面板贴图裁出来的），
  //   `collapsed` = 静止收起态（块自己的贴图）。两帧的**块内平均色/alpha** 必须接近。
  w.SetCaptureService(&svc);
  w.SetExpanded(false);
  // 形变末段：让动画真的在跑（morphReversed 由 anim 状态决定），再按 p=0.99 出图。
  for (int i = 0; i < 2 && w.animating(); ++i) {
    w.TickAnimation();
    Sleep(1);
  }
  if (w.animating()) {
    RenderSurface tail;
    if (w.RenderToSurface(0.99, &tail)) {
      Renderer::SavePng(dir + L"\\widget-collapse-tail.png", tail);
      Log::Info(L"dump-widget: 收起末段帧 " + std::to_wstring(tail.w) + L"x" +
                std::to_wstring(tail.h));
    }
  }
  for (int i = 0; i < 800 && w.animating(); ++i) {
    w.TickAnimation();
    Sleep(1);
  }
  Sleep(500);   // 等收起态的背板帧
  RenderSurface col;
  const bool ok3 = w.RenderToSurface(1.0, &col);
  if (ok3) Renderer::SavePng(dir + L"\\widget-collapsed.png", col);
  Log::Info(L"dump-widget: 收起态帧 " + std::to_wstring(col.w) + L"x" + std::to_wstring(col.h) +
            L" ok=" + std::to_wstring(ok3 ? 1 : 0));

  w.Destroy();
  svc.Stop();
  return (ok1 && ok2) ? 0 : 2;
}

}  // namespace mf
