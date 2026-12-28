// MacFolder · ui/BubbleWindow.cpp
// B7b-3b / 3c（2026-10-28）：自绘分层气泡的实现。设计理由见头文件开头。

#include "ui/BubbleWindow.h"

#include <algorithm>
#include <cstring>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"

namespace mf {
namespace {

constexpr const wchar_t* kBubbleClass = L"MacFolderBubble";
// 锚点 → 气泡的缝（DIP）。6 与桌面图标的"名称到图标"缝同量级：
//   太近会显得"贴在条目上"，太远会看不出它属于哪一格。
constexpr int kBubbleGapDip = 6;

bool g_classRegistered = false;

}  // namespace

bool BubbleWindow::EnsureClass(HINSTANCE hinst) {
  if (g_classRegistered) return true;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = &BubbleWindow::WndProc;
  wc.hInstance = hinst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kBubbleClass;
  ATOM atom = RegisterClassExW(&wc);
  const DWORD e = GetLastError();
  g_classRegistered = (atom != 0) || (e == ERROR_CLASS_ALREADY_EXISTS);
  if (!g_classRegistered) {
    Log::Error(L"BubbleWindow: RegisterClassExW 失败 err=" + std::to_wstring(e) +
               L" msg=" + HrText(HRESULT_FROM_WIN32(e)));
  }
  return g_classRegistered;
}

BubbleWindow::~BubbleWindow() { Destroy(); }

bool BubbleWindow::Create(HINSTANCE hinst) {
  if (hwnd_) return true;
  if (!EnsureClass(hinst)) return false;
  // ⚠ 顺序无关但语义相关：
  //   LAYERED      —— ULW 必须（逐像素 alpha）；
  //   TRANSPARENT  —— 点击穿透（气泡压在条目上时不能吃掉那一击）；
  //   TOOLWINDOW   —— 不进任务栏 / 不出现在 Alt+Tab；
  //   NOACTIVATE   —— 不抢焦点（挂件本身是 NOACTIVATE 的桌面挂件，气泡更不该激活）；
  //   TOPMOST      —— 必须压在挂件之上（挂件自己也是 topmost）。
  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                              WS_EX_TOPMOST,
                          kBubbleClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, hinst,
                          this);
  if (!hwnd_) {
    const DWORD e = GetLastError();
    Log::Error(L"BubbleWindow: CreateWindowExW 失败 err=" + std::to_wstring(e) + L" msg=" +
               HrText(HRESULT_FROM_WIN32(e)));
    return false;
  }
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  return true;
}

void BubbleWindow::ReleaseUlw() {
  if (dibDc_ && dibOld_) {
    SelectObject(dibDc_, dibOld_);
    dibOld_ = nullptr;
  }
  if (dibBmp_) {
    DeleteObject(dibBmp_);
    dibBmp_ = nullptr;
  }
  if (dibDc_) {
    DeleteDC(dibDc_);
    dibDc_ = nullptr;
  }
  if (screenDc_ && hwnd_) ReleaseDC(hwnd_, screenDc_);
  screenDc_ = nullptr;
  dibBits_ = nullptr;
  dibW_ = dibH_ = 0;
}

void BubbleWindow::Destroy() {
  Hide();
  ReleaseUlw();
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

void BubbleWindow::Hide() {
  // ⚠ 不 DestroyWindow（只 ShowWindow(SW_HIDE)）：气泡是高频但短暂的对象，
  //   每次销毁/重建窗口会带来一次窗口类查找 + z 序重排（实测在动画期会顶出一帧的长尾）。
  if (hwnd_ && visible_) ShowWindow(hwnd_, SW_HIDE);
  visible_ = false;
}

// ---- 纯函数落位：见头文件的规则 ①②③ ----
//   为什么放在这里而不是 FolderWindow：落位规则与"DIP/x 工作区"无关（入参全是物理像素），
//   抽成纯函数后 `--test-widget` 可以在**不建窗口**的情况下断言"贴底会翻到上方""贴边会夹回来"。
RECT BubbleWindow::PlaceFor(const RECT& anchorScreen, int w, int h, const RECT& workArea,
                            int gapPx) {
  if (w <= 0 || h <= 0) return RECT{};
  RECT r{};
  const int anchorW = anchorScreen.right - anchorScreen.left;
  r.left = anchorScreen.left + (anchorW - w) / 2;   // 居中（整数除法的偏差 ≤1px，可接受）
  r.top = anchorScreen.bottom + gapPx;
  r.right = r.left + w;
  r.bottom = r.top + h;
  // ② 下方放不下 ⇒ 翻到上方（判据用**工作区**底而不是屏幕底：任务栏区域不该被压）
  if (r.bottom > workArea.bottom) {
    r.bottom = anchorScreen.top - gapPx;
    r.top = r.bottom - h;
  }
  // ③ 夹回工作区。左右优先（气泡太宽时至少保证左边界可见），上下其次。
  if (r.left < workArea.left) {
    r.right += workArea.left - r.left;
    r.left = workArea.left;
  }
  if (r.right > workArea.right) {
    const int d = r.right - workArea.right;
    r.left -= d;
    r.right -= d;
    if (r.left < workArea.left) r.left = workArea.left;
  }
  if (r.top < workArea.top) {
    r.bottom += workArea.top - r.top;
    r.top = workArea.top;
  }
  if (r.bottom > workArea.bottom) {
    const int d = r.bottom - workArea.bottom;
    r.top -= d;
    r.bottom -= d;
    if (r.top < workArea.top) r.top = workArea.top;
  }
  return r;
}

bool BubbleWindow::Present(const RenderSurface& s, const RECT& dst) {
  if (!hwnd_) return false;
  const auto fail = [this] {
    ShowWindow(hwnd_, SW_HIDE);
    visible_ = false;
    return false;
  };
  if (s.w <= 0 || s.h <= 0 || static_cast<size_t>(s.w) > SIZE_MAX / 4 / s.h ||
      s.bgra.size() != static_cast<size_t>(s.w) * static_cast<size_t>(s.h) * 4)
    return fail();

  if (dibW_ != s.w || dibH_ != s.h || !dibBmp_ || !dibDc_) {
    ReleaseUlw();
    screenDc_ = GetDC(hwnd_);
    if (!screenDc_) {
      Log::Error(L"BubbleWindow: GetDC 失败");
      return fail();
    }
    dibDc_ = CreateCompatibleDC(screenDc_);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = s.w;
    bi.bmiHeader.biHeight = -s.h;   // top-down（与渲染器输出同向）
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dibBmp_ = CreateDIBSection(screenDc_, &bi, DIB_RGB_COLORS, &dibBits_, nullptr, 0);
    if (!dibBmp_ || !dibDc_ || !dibBits_) {
      Log::Error(L"BubbleWindow: CreateDIBSection 失败 err=" + std::to_wstring(GetLastError()));
      ReleaseUlw();
      return fail();
    }
    dibOld_ = SelectObject(dibDc_, dibBmp_);
    if (!dibOld_) {
      ReleaseUlw();
      return fail();
    }
    dibW_ = s.w;
    dibH_ = s.h;
  }
  memcpy(dibBits_, s.bgra.data(), s.bgra.size());

  // KI-055：先定位，ULW 的 pptDst 保持为空。送图成功后才显示。
  if (!SetWindowPos(hwnd_, HWND_TOPMOST, dst.left, dst.top, dst.right - dst.left,
                    dst.bottom - dst.top, SWP_NOACTIVATE))
    return fail();
  POINT ptSrc{0, 0};
  SIZE sz{(LONG)s.w, (LONG)s.h};
  BLENDFUNCTION bf{};
  bf.BlendOp = AC_SRC_OVER;
  bf.SourceConstantAlpha = 255;
  bf.AlphaFormat = AC_SRC_ALPHA;
  if (!UpdateLayeredWindow(hwnd_, screenDc_, nullptr, &sz, dibDc_, &ptSrc, 0, &bf, ULW_ALPHA)) {
    Log::Error(L"BubbleWindow: UpdateLayeredWindow 失败 err=" + std::to_wstring(GetLastError()));
    return fail();
  }
  if (!SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW))
    return fail();
  return true;
}

bool BubbleWindow::Show(Renderer& renderer, const std::wstring& text, const RECT& anchorScreen,
                        const RECT& workArea, UINT dpi, int maxTextWidthPx, bool dark) {
  if (text.empty()) {
    Hide();
    return false;
  }
  if (!Create(GetModuleHandleW(nullptr))) return false;

  BubbleInput in;
  in.text = text;
  in.maxTextWidthPx = maxTextWidthPx;
  in.dpi = (dpi != 0) ? dpi : 96;
  in.dark = dark;

  RenderSurface surface;
  BubbleMetrics metrics;
  if (!renderer.RenderBubble(in, &surface, &metrics)) {
    Log::Warn(L"BubbleWindow: 气泡出图失败（不显示）: " + text);
    return false;
  }
  metrics_ = metrics;
  rect_ = PlaceFor(anchorScreen, surface.w, surface.h, workArea, DipToPx(kBubbleGapDip, in.dpi));
  if (!Present(surface, rect_)) return false;
  visible_ = true;
  return true;
}

LRESULT CALLBACK BubbleWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    // 双保险（样式里已有 WS_EX_NOACTIVATE / WS_EX_TRANSPARENT）：
    //   点气泡 → 不激活、命中测试穿透到下面。
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_NCHITTEST:
      return HTTRANSPARENT;
    case WM_ERASEBKGND:
      return 1;   // ULW 自己管像素，别让 GDI 刷一遍背景
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace mf
