#include <windows.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Log.h"
#include "probe/DxgiCapture.h"
#include "probe/ShotCapture.h"

using namespace mf;

namespace {
constexpr wchar_t kCls[] = L"MfAbDiag.Blue";
bool g_reg = false;

LRESULT CALLBACK P(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_ERASEBKGND || m == WM_PAINT) {
    PAINTSTRUCT ps{};
    HDC dc = (m == WM_PAINT) ? BeginPaint(h, &ps) : (HDC)w;
    RECT r{};
    GetClientRect(h, &r);
    HBRUSH b = CreateSolidBrush(RGB(255, 0, 0));
    FillRect(dc, &r, b);
    DeleteObject(b);
    if (m == WM_PAINT) EndPaint(h, &ps);
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

void Stats(const std::vector<unsigned char>& px, const char* tag) {
  if (px.empty()) { Log::Info(Widen(std::string(tag) + ": 空")); return; }
  double r = 0, g = 0, b = 0;
  for (size_t i = 0; i + 3 < px.size(); i += 4) { b += px[i]; g += px[i+1]; r += px[i+2]; }
  size_t n = px.size() / 4;
  wchar_t buf[256]{};
  _snwprintf_s(buf, _TRUNCATE, L"%S: n=%zu 平均 R=%.1f G=%.1f B=%.1f  首像素=(%u,%u,%u)", tag, n,
               r/n, g/n, b/n, px[2], px[1], px[0]);
  Log::Info(buf);
}
}  // namespace

int wmain() {
  LogConfig lc; lc.alsoStdout = true; lc.dir.clear();
  Log::Init(lc);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

  Log::Info(L"===== A/B 诊断开始 =====");

  // 一个纯红窗口，放在工作区中心偏左
  WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW|CS_VREDRAW;
  wc.lpfnWndProc = P; wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.lpszClassName = kCls;
  g_reg = (RegisterClassExW(&wc) != 0) || (GetLastError() == ERROR_CLASS_ALREADY_EXISTS);

  int x = 300, y = 300;
  HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, kCls, L"MF-AB", WS_POPUP | WS_VISIBLE, x, y, 200, 200,
                           nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  Log::Info(h ? L"红窗已创建" : L"红窗创建失败");
  Sleep(500);

  RECT region{x - 30, y - 30, x + 230, y + 230};   // 260x260

  // A：显示
  ShowWindow(h, SW_SHOWNOACTIVATE); Sleep(400);
  std::vector<unsigned char> fa; int aw=0, ah=0;
  bool okA = CaptureRegionToBgra(region, &fa, &aw, &ah);
  wchar_t b1[128]{}; _snwprintf_s(b1, _TRUNCATE, L"帧A(显示) ok=%d %dx%d", okA?1:0, aw, ah); Log::Info(b1);
  Stats(fa, "A(显示)");

  // B：隐藏
  ShowWindow(h, SW_HIDE); Sleep(400);
  std::vector<unsigned char> fb; int bw=0, bh=0;
  bool okB = CaptureRegionToBgra(region, &fb, &bw, &bh);
  wchar_t b2[128]{}; _snwprintf_s(b2, _TRUNCATE, L"帧B(隐藏) ok=%d %dx%d", okB?1:0, bw, bh); Log::Info(b2);
  Stats(fb, "B(隐藏)");

  // 逐点差异
  if (okA && okB && fa.size() == fb.size()) {
    int changed = 0;
    for (size_t i = 0; i + 3 < fa.size(); i += 4) {
      int d = std::abs((int)fa[i]-(int)fb[i]) + std::abs((int)fa[i+1]-(int)fb[i+1]) + std::abs((int)fa[i+2]-(int)fb[i+2]);
      if (d > 24) ++changed;
    }
    wchar_t b3[256]{}; _snwprintf_s(b3, _TRUNCATE, L"★ 差异像素 = %d / %zu", changed, fa.size()/4); Log::Info(b3);
  } else {
    Log::Info(L"★ 两帧无法比较（尺寸不同或取帧失败）");
  }

  // 再来一次：同样的 A/B，但这次用 DxgiCapture 常驻（不每次重建）
  Log::Info(L"--- 对照：常驻同一个 DxgiCapture，重复抓同一区域 ---");
  {
    DxgiCapture cap;
    if (!cap.Init()) { Log::Info(L"常驻 Init 失败"); }
    else {
      ShowWindow(h, SW_SHOWNOACTIVATE); Sleep(400);
      std::vector<unsigned char> a2; int w2=0,h2=0;
      bool o1 = cap.CaptureBgra(region, &a2, &w2, &h2);
      Stats(a2, "常驻A(显示)");
      ShowWindow(h, SW_HIDE); Sleep(400);
      std::vector<unsigned char> b2v; int w3=0,h3=0;
      bool o2 = cap.CaptureBgra(region, &b2v, &w3, &h3);
      Stats(b2v, "常驻B(隐藏)");
      if (o1 && o2 && a2.size()==b2v.size()) {
        int ch=0; for (size_t i=0;i+3<a2.size();i+=4){int d=std::abs((int)a2[i]-(int)b2v[i])+std::abs((int)a2[i+1]-(int)b2v[i+1])+std::abs((int)a2[i+2]-(int)b2v[i+2]); if(d>24)++ch;}
        wchar_t b4[256]{}; _snwprintf_s(b4,_TRUNCATE,L"★ 常驻差异像素 = %d / %zu", ch, a2.size()/4); Log::Info(b4);
      }
    }
  }

  if (h) DestroyWindow(h);
  Log::Info(L"===== A/B 诊断结束 =====");
  Log::Shutdown();
  return 0;
}
