#include <windows.h>

#include <cstdio>
#include <string>

#include "common/Log.h"
#include "probe/DxgiCapture.h"

using namespace mf;

namespace {
constexpr wchar_t kRedClass[] = L"MfRecheck.RedWin2";
constexpr wchar_t kBlueClass[] = L"MfRecheck.BlueWin2";

LRESULT CALLBACK SolidProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_ERASEBKGND:
    case WM_PAINT: {
      HDC dc = nullptr;
      PAINTSTRUCT ps{};
      bool fp = (m == WM_PAINT);
      dc = fp ? BeginPaint(h, &ps) : (HDC)w;
      RECT r{};
      GetClientRect(h, &r);
      // 用窗口的类名区分颜色：红 / 蓝（红蓝对称性被打破）
      wchar_t cls[128]{};
      GetClassNameW(h, cls, 128);
      COLORREF c = (wcscmp(cls, kRedClass) == 0) ? RGB(255, 0, 0) : RGB(0, 0, 255);
      HBRUSH b = CreateSolidBrush(c);
      FillRect(dc, &r, b);
      DeleteObject(b);
      if (fp) EndPaint(h, &ps);
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(h, m, w, l);
}

HWND MakeSolid(const wchar_t* cls, int x, int y, int size) {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = SolidProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = cls;
  RegisterClassExW(&wc);
  HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, cls, L"MF-SOLID", WS_POPUP | WS_VISIBLE, x, y, size,
                           size, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (h) {
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
  }
  return h;
}

void ProbeWindow(const char* label, HWND h, DxgiCapture* cap) {
  RECT wr{};
  GetWindowRect(h, &wr);
  RECT region{wr.left + 16, wr.top + 16, wr.right - 16, wr.bottom - 16};
  int hdrSeen = 0, sdrSeen = 0, hdrSwapped = 0, sdrSwapped = 0;
  wchar_t lastHdr[200] = L"(无 HDR 帧)", lastSdr[200] = L"(无 8bit 帧)";
  for (int i = 0; i < 24; ++i) {
    DxgiCapture::NudgeWindow(h);
    DxgiCapture::Sample s;
    if (!cap->SampleRegion(region, &s)) continue;
    bool isRed = (std::string(label) == "RED");
    // 期望：红 → R 高 B 低；蓝 → B 高 R 低
    bool ok = isRed ? (s.r > s.b + 100) : (s.b > s.r + 100);
    wchar_t line[200]{};
    _snwprintf_s(line, _TRUNCATE, L"R=%.0f G=%.0f B=%.0f", s.r, s.g, s.b);
    if (s.hdr) { ++hdrSeen; if (!ok) { ++hdrSwapped; wcscpy_s(lastHdr, line); } }
    else { ++sdrSeen; if (!ok) { ++sdrSwapped; wcscpy_s(lastSdr, line); } }
  }
  Log::Info(std::wstring(L"--- ") + Widen(label) + L" 窗口（" +
            (std::string(label) == "RED" ? L"纯红 RGB(255,0,0)" : L"纯蓝 RGB(0,0,255)") + L"）---");
  wchar_t buf[400]{};
  _snwprintf_s(buf, _TRUNCATE,
               L"  HDR 帧 %d 次：颜色错误 %d 次   样例值 %s", hdrSeen, hdrSwapped, lastHdr);
  Log::Info(buf);
  _snwprintf_s(buf, _TRUNCATE,
               L"  8bit 帧 %d 次：颜色错误 %d 次   样例值 %s", sdrSeen, sdrSwapped, lastSdr);
  Log::Info(buf);
  if (hdrSwapped > 0 && sdrSwapped == 0) {
    Log::Warn(L"  ★ 判据：同一窗口、同一区域，8bit 帧全对、HDR 帧全错 → "
              L"ReadPixel 的 HDR 分支 R/B 通道写反（实测复现）");
  }
}
}  // namespace

int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);
  Log::Info(L"===== 复检夹具 test-swap 开始 =====");
  Log::Info(L"目的：用**非对称颜色**（纯红/纯蓝）驱动真实桌面复制，验证 HDR 分支的通道顺序缺陷"
            L"是否产生可见的错误读数。品红(R=B=255)是对称的，会掩盖该缺陷。");

  DxgiCapture cap;
  if (!cap.Init()) { Log::Error(L"Init 失败"); Log::Shutdown(); return 0; }

  HWND red = MakeSolid(kRedClass, 300, 700, 140);
  HWND blue = MakeSolid(kBlueClass, 500, 700, 140);
  if (!red || !blue) { Log::Error(L"测试窗创建失败"); Log::Shutdown(); return 0; }
  Sleep(400);

  ProbeWindow("RED", red, &cap);
  ProbeWindow("BLUE", blue, &cap);

  DestroyWindow(red);
  DestroyWindow(blue);
  Log::Info(L"===== 复检夹具 test-swap 结束 =====");
  Log::Shutdown();
  return 0;
}
