#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "common/Dpi.h"
#include "common/Log.h"
#include "probe/DxgiCapture.h"
#include "ui/FolderWindow.h"

using namespace mf;

// 决定性测量：把挂件放到指定位置，直接读该处的**真实屏幕像素**，
// 再与"挂件被隐藏时"的像素比较 —— 不依赖任何窗口语义推断。
//
// 关键：同一个 DIB，用三种 BLENDFUNCTION 组合各 UpdateLayeredWindow 一次，
// 读回像素，看哪一种能得到"期望的占位色"。
int wmain() {
  LogConfig lc; lc.alsoStdout = true; lc.dir.clear();
  Log::Init(lc);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  EnablePerMonitorDpiAwareness();

  Log::Info(L"===== 像素直读诊断开始 =====");

  DxgiCapture cap;
  if (!cap.Init()) { Log::Error(L"Init 失败"); Log::Shutdown(); return 0; }

  // 直接建一个窗口，自己画 + 自己指定 BLENDFUNCTION（不走 FolderWindow，便于对照）
  const int X = 300, Y = 300, SZ = 120;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"MfPixelDiag";
  RegisterClassExW(&wc);
  HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"MfPixelDiag",
                           L"diag", WS_POPUP, X, Y, SZ, SZ, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  if (!h) { Log::Error(L"窗口创建失败"); Log::Shutdown(); return 0; }

  RECT region{X - 20, Y - 20, X + SZ + 20, Y + SZ + 20};
  auto ReadCenter = [&](const wchar_t* tag) {
    std::vector<unsigned char> px; int ww = 0, hh = 0;
    // 假设：AcquireNextFrame 可能送**上一次改动之前**的陈旧帧（桌面复制的固有语义）。
    //   故先"排空"若干帧，再取真正要用的那一帧。
    for (int d = 0; d < 4; ++d) {
      SetWindowPos(h, nullptr, X - 1, Y - 1, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
      Sleep(50);
      SetWindowPos(h, nullptr, X, Y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
      cap.AcquireOnly();   // 丢弃
      Sleep(60);
    }
    bool ok = false;
    for (int i = 0; i < 8 && !ok; ++i) {
      SetWindowPos(h, nullptr, X - 1, Y - 1, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
      Sleep(50);
      SetWindowPos(h, nullptr, X, Y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
      Sleep(120);
      ok = cap.CaptureBgra(region, &px, &ww, &hh);
    }
    if (!ok) { Log::Error(L"取帧失败"); return; }
    int cx = ww / 2, cy = hh / 2;
    size_t o = ((size_t)cy * ww + cx) * 4;
    wchar_t b[320]{};
    _snwprintf_s(b, _TRUNCATE, L"%-38s 中心像素 B=%3u G=%3u R=%3u", tag, px[o], px[o + 1], px[o + 2]);
    Log::Info(b);
  };

  // 造 DIB：整块填**品红**（项目里已验证可靠的判据色，duplication 探针用它拿到过 9216/9216）
  HDC screen = GetDC(nullptr);
  HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
  bi.bmiHeader.biWidth = SZ;
  bi.bmiHeader.biHeight = -SZ;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  HGDIOBJ oldb = SelectObject(mem, bmp);
  HBRUSH br = CreateSolidBrush(RGB(255, 0, 255));
  RECT fr{0, 0, SZ, SZ};
  FillRect(mem, &fr, br);
  DeleteObject(br);
  {
    unsigned char* p = (unsigned char*)bits;
    for (size_t i = 0; i < (size_t)SZ * SZ; ++i) p[i * 4 + 3] = 255;
  }

  POINT ptSrc{0, 0};
  SIZE sz{SZ, SZ};

  // 用项目已验证的 CountMagenta（R>=240,G<=24,B>=240）当判据 —— 比"读中心像素"稳健得多
  BLENDFUNCTION bf{};
  bf.BlendOp = AC_SRC_OVER;
  bf.SourceConstantAlpha = 255;
  bf.AlphaFormat = AC_SRC_ALPHA;
  SetWindowPos(h, nullptr, X, Y, SZ, SZ, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  BOOL ok = UpdateLayeredWindow(h, screen, nullptr, &sz, mem, &ptSrc, 0, &bf, ULW_ALPHA);
  {
    wchar_t b[200]{}; _snwprintf_s(b, _TRUNCATE, L"UpdateLayeredWindow(品红, alpha=255, SRC_ALPHA) ok=%d err=%lu",
                                   ok ? 1 : 0, ok ? 0UL : GetLastError());
    Log::Info(b);
  }
  Sleep(500);

  auto CountNow = [&](const wchar_t* tag) {
    int best = 0, tot = 0;
    for (int i = 0; i < 10; ++i) {
      DxgiCapture::NudgeWindow(h);
      int m = 0, t = 0;
      RECT box{};
      DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
      if (cap.CountMagenta(region, &m, &t, &box, &f)) { if (m > best) { best = m; tot = t; } }
    }
    wchar_t b[256]{}; _snwprintf_s(b, _TRUNCATE, L"%-28s 品红=%d / 总数=%d", tag, best, tot);
    Log::Info(b);
    return best;
  };

  // 关键对照：同一个分层窗口，先"普通层"测、再"TOPMOST"测。
  //   若 TOPMOST 能拍到、普通层拍不到 → 说明窗口本身渲染正常，之前拍不到只是**被别的窗口盖住**。
  Log::Info(L"--- 对照 1：普通 z 序（可能被用户窗口盖住）---");
  SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  Sleep(300);
  int magNormal = CountNow(L"普通 z 序");

  Log::Info(L"--- 对照 2：HWND_TOPMOST（保证在最上层）---");
  SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  Sleep(400);
  int magTop = CountNow(L"TOPMOST");

  Log::Info(L"--- 对照 3：TOPMOST + 隐藏（应为 0，证明判据可反证）---");
  ShowWindow(h, SW_HIDE);
  Sleep(400);
  int magHidden = CountNow(L"TOPMOST+隐藏");

  if (magTop > 0 && magHidden == 0) {
    Log::Info(L"★ 结论 A：分层窗口 **确实产生可见像素**，且判据两端可反证（显示拍到、隐藏拍不到）");
  } else if (magTop == 0) {
    Log::Info(L"★ 结论 B：即使 TOPMOST 也拍不到 → 分层窗口内容未进入桌面合成（或本机捕获语义不同）");
  }
  if (magNormal == 0 && magTop > 0) {
    Log::Info(L"★ 结论 C：普通 z 序拍不到、TOPMOST 拍得到 ⇒ 之前的「看不见」是被用户窗口遮挡，"
              L"不是渲染缺陷（截图须在有空档的桌面拍）");
  }

  SelectObject(mem, oldb);
  DeleteObject(bmp);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  DestroyWindow(h);
  Log::Info(L"===== 像素直读诊断结束 =====");
  Log::Shutdown();
  return 0;
}
