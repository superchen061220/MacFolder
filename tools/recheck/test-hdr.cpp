#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "common/Log.h"
// 复检夹具：直接把实现包含进本 TU，以便调用其**匿名命名空间里的 ReadPixel**
// —— 测的是真实编译产物里的那段代码，不是另抄一份逻辑（否则证明不了任何事）。
#include "probe/DxgiCapture.cpp"

using namespace mf;

namespace {

constexpr wchar_t kRedClass[] = L"MfRecheck.RedWin";

LRESULT CALLBACK RedProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_ERASEBKGND:
    case WM_PAINT: {
      HDC dc = nullptr;
      PAINTSTRUCT ps{};
      bool fromPaint = (m == WM_PAINT);
      if (fromPaint) dc = BeginPaint(h, &ps); else dc = (HDC)w;
      RECT r{};
      GetClientRect(h, &r);
      HBRUSH b = CreateSolidBrush(RGB(255, 0, 0));   // 纯红：R/B 对称性被打破
      FillRect(dc, &r, b);
      DeleteObject(b);
      if (fromPaint) EndPaint(h, &ps);
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(h, m, w, l);
}

void PutHalf(unsigned char* p, float v) {
  unsigned short hf = 0;
  if (v == 1.0f) hf = 0x3C00;
  else if (v == 0.0f) hf = 0x0000;
  else if (v == 0.5f) hf = 0x3800;
  p[0] = (unsigned char)(hf & 0xFF);
  p[1] = (unsigned char)(hf >> 8);
}

}  // namespace

int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);

  Log::Info(L"===== 复检夹具 test-hdr 开始 =====");

  // ---------- T1/T2：合成缓冲，确定性验证通道顺序 ----------
  {
    unsigned char hdr[8] = {0};
    PutHalf(hdr + 0, 1.0f);   // R
    PutHalf(hdr + 2, 0.0f);   // G
    PutHalf(hdr + 4, 0.0f);   // B
    PutHalf(hdr + 6, 1.0f);   // A
    Rgb c = ReadPixel(hdr, 8, 0, 0, true);
    wchar_t buf[320]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"T1 合成 R16G16B16A16_FLOAT（内存序 R=1,G=0,B=0）→ ReadPixel 返回 R=%u G=%u B=%u  [期望 R=255 G=0 B=0]",
                 c.r, c.g, c.b);
    Log::Info(buf);
  }
  {
    unsigned char sdr[4] = {0, 0, 255, 255};   // B8G8R8A8_UNORM 内存序 B,G,R,A
    Rgb c = ReadPixel(sdr, 4, 0, 0, false);
    wchar_t buf[320]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"T2 合成 B8G8R8A8_UNORM（内存序 B=0,G=0,R=255）→ ReadPixel 返回 R=%u G=%u B=%u  [期望 R=255 G=0 B=0]",
                 c.r, c.g, c.b);
    Log::Info(buf);
  }

  // ---------- T3：活体桌面采样 —— 纯红窗口，看真实帧格式与读出的颜色 ----------
  {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = RedProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kRedClass;
    RegisterClassExW(&wc);

    int x = 700, y = 500;
    HWND red = CreateWindowExW(WS_EX_TOOLWINDOW, kRedClass, L"MF-RED", WS_POPUP | WS_VISIBLE,
                               x, y, 120, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!red) {
      Log::Error(L"T3 红窗创建失败，跳过");
    } else {
      SetWindowPos(red, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      RedrawWindow(red, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
      Sleep(400);

      RECT wr{};
      GetWindowRect(red, &wr);
      RECT region{wr.left + 20, wr.top + 20, wr.right - 20, wr.bottom - 20};

      DxgiCapture cap;
      if (!cap.Init()) {
        Log::Error(L"T3 桌面复制初始化失败（跳过活体部分）");
      } else {
        DxgiCapture::Sample best;
        bool got = false;
        DXGI_FORMAT lastFmt = DXGI_FORMAT_UNKNOWN;
        for (int i = 0; i < 6; ++i) {
          DxgiCapture::NudgeWindow(red);
          DxgiCapture::Sample s;
          if (cap.SampleRegion(region, &s)) { best = s; got = true; lastFmt = s.format; }
        }
        if (got) {
          wchar_t buf[384]{};
          _snwprintf_s(buf, _TRUNCATE,
                       L"T3 活体采样（纯红窗 RGB(255,0,0)）→ 帧格式=%s hdr分支=%d  平均 R=%.1f G=%.1f B=%.1f  [期望 R≈255 G≈0 B≈0]",
                       DxgiFormatName(lastFmt), best.hdr ? 1 : 0, best.r, best.g, best.b);
          Log::Info(buf);
        } else {
          Log::Error(L"T3 活体采样未取到帧");
        }
      }
      DestroyWindow(red);
    }
  }

  Log::Info(L"===== 复检夹具 test-hdr 结束 =====");
  Log::Shutdown();
  return 0;
}
