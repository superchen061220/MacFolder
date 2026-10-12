#include "ui/FolderWindow.h"

#include <dwmapi.h>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdi32.lib")

namespace mf {
namespace {

constexpr wchar_t kClassName[] = L"MacFolder.FolderWidget";

// 圆角 + 半透明占位色（B1 只证明"窗口能钉底、能被遮、不占任务栏"）
constexpr BYTE kPlaceholderAlpha = 0xE8;
constexpr COLORREF kPlaceholderColor = RGB(0x3A, 0x3D, 0x44);

bool g_classRegistered = false;

void RegisterClassOnce(HINSTANCE hInst) {
  if (g_classRegistered) return;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = &FolderWindow::WndProc;
  wc.hInstance = hInst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;   // 分层窗口自绘
  wc.lpszClassName = kClassName;
  ATOM atom = RegisterClassExW(&wc);
  DWORD e = GetLastError();
  wchar_t diag[256]{};
  _snwprintf_s(diag, _TRUNCATE, L"FolderWindow: RegisterClassExW atom=%u lastErr=%lu cls=%s hInst=%p",
               (unsigned)atom, e, kClassName, (void*)hInst);
  mf::Log::Info(diag);
  g_classRegistered = (atom != 0) || (e == ERROR_CLASS_ALREADY_EXISTS);
  if (!g_classRegistered) {
    mf::Log::Error(std::wstring(L"FolderWindow: RegisterClassExW 失败 err=") + mf::HrText(HRESULT_FROM_WIN32(e)));
  }
}

}  // namespace

bool FolderWindow::Create(HINSTANCE hInst, int x, int y) {
  hInst_ = hInst;
  RegisterClassOnce(hInst);
  if (!g_classRegistered) {
    mf::Log::Error(L"FolderWindow: 窗口类未注册成功，CreateWindowExW 必然失败");
    return false;
  }

  // 尺寸：DIP → 物理像素（创建时用系统 DPI；WM_DPICHANGED 再校正）
  dpi_ = mf::SystemDpi();
  int px = mf::DipToPx(kDipSize, dpi_);

  // 初始位置做一次工作区 clamp（设计-v4 §3 边缘避让的最小子集：完整矩阵归 B4）
  POINT pt{x, y};
  RECT work = mf::WorkAreaForPoint(pt);
  if (x < work.left) x = work.left;
  if (y < work.top) y = work.top;
  if (x + px > work.right) x = work.right - px;
  if (y + px > work.bottom) y = work.bottom - px;

  wchar_t pre[256]{};
  _snwprintf_s(pre, _TRUNCATE,
               L"FolderWindow: 准备 CreateWindowExW cls=%s hInst=%p pos=(%d,%d) size=%d ex=0x%08IX style=0x%08IX",
               kClassName, (void*)hInst, x, y, px,
               (UINT_PTR)(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE), (UINT_PTR)WS_POPUP);
  mf::Log::Info(pre);

  hwnd_ = CreateWindowExW(
      WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
      kClassName, L"MacFolder",
      WS_POPUP,
      x, y, px, px,
      nullptr, nullptr, hInst, nullptr);   // B1 排查：不传 this（排除 WM_NCCREATE 路径）

  if (!hwnd_) {
    DWORD e = GetLastError();
    wchar_t msg[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e,
                   MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), msg, 512, nullptr);
    wchar_t buf[768]{};
    _snwprintf_s(buf, _TRUNCATE, L"FolderWindow: CreateWindowExW 失败 err=%lu msg=%s", e, msg);
    mf::Log::Error(buf);
    return false;
  }
  // 手动补上 userdata（上面没传 lpCreateParams）
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

  // ⚠ 不能用 SetLayeredWindowAttributes：它与 UpdateLayeredWindow 互斥
  //   （B1 实测：先设 LWA_ALPHA 再 UpdateLayeredWindow → ERROR_INVALID_PARAMETER(87)）。
  // alpha 由 UpdateLayeredWindow 的 BLENDFUNCTION.SourceConstantAlpha 提供。

  // DPI 变化时重算（PerMonitorV2）
  ApplyDpiForWindow();

  // ⚠⚠ B1 复检补做截图时实测（2026-10-12）—— 这是一个**产品级缺陷**，务必保留本注释：
  //   原实现把首次绘制放在 WM_CREATE 里 `PostMessageW(WM_APP + 10)`，靠消息循环来画。
  //   在常驻路径（RunApp 有消息循环）没问题；但**任何不走消息循环的调用方**
  //   （探针、测试、将来的 --test-* 程序内驱动）拿到的都是一个
  //   **没有内容、且 IsWindowVisible()=0** 的窗口 —— 实测日志里就是
  //   `探测窗(挂载前) ... vis=0`，截图因此拍到的是窗口背后的桌面图标。
  //   分层窗口没有 UpdateLayeredWindow 内容 = 完全透明，人眼与截图都看不到。
  //   ⇒ 修复：Create() 自己保证"返回即已可见且已绘制"，不依赖调用方有没有消息循环。
  //     （保留 WM_APP+10 分支作为兼容，重复绘制无副作用。）
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  UpdateLayeredContent();

  hitTable_.clear();
  RECT r{0, 0, px, px};
  hitTable_.push_back(r);

  // 种下初始位置：即使从未收到 WM_WINDOWPOSCHANGED（例如窗口不动），退出时也有值可存
  lastPos_.x = x;
  lastPos_.y = y;
  hasLastPos_ = true;

  mf::Log::Info(std::wstring(L"FolderWindow: 已创建 ") + std::to_wstring(px) + L"px @ dpi=" +
                std::to_wstring(dpi_) + L" pos=(" + std::to_wstring(x) + L"," + std::to_wstring(y) + L")");
  return true;
}

void FolderWindow::Destroy() {
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

void FolderWindow::ApplyDpiForWindow() {
  dpi_ = mf::DpiForWindow(hwnd_);
  int px = mf::DipToPx(kDipSize, dpi_);
  RECT r = rect();
  SetWindowPos(hwnd_, nullptr, r.left, r.top, px, px, SWP_NOZORDER | SWP_NOACTIVATE);
  hitTable_.clear();
  hitTable_.push_back(RECT{0, 0, px, px});
}

void FolderWindow::UpdateLayeredContent() {
  // B1 占位：纯色 + 圆角。真渲染（D2D + 液态玻璃）归 B4/B7a-2。
  HDC screen = GetDC(hwnd_);
  HDC mem = CreateCompatibleDC(screen);
  RECT r{};
  GetClientRect(hwnd_, &r);
  int w = r.right - r.left, h = r.bottom - r.top;
  if (w <= 0 || h <= 0) {
    if (mem) DeleteDC(mem);
    if (screen) ReleaseDC(hwnd_, screen);
    return;
  }

  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;   // top-down
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;

  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bmp) {
    if (mem) DeleteDC(mem);
    if (screen) ReleaseDC(hwnd_, screen);
    return;
  }
  HGDIOBJ old = SelectObject(mem, bmp);

  // 清成全透明（预乘 alpha 的 32bpp：0 = 全透）
  memset(bits, 0, (size_t)w * h * 4);

  // 画圆角矩形占位
  int radius = mf::DipToPx(24, dpi_);   // tile-radius 24 DIP（设计-v4 §4）
  HBRUSH brush = CreateSolidBrush(kPlaceholderColor);
  HPEN pen = CreatePen(PS_SOLID, 1, RGB(0xFF, 0xFF, 0xFF));
  HGDIOBJ oldBrush = SelectObject(mem, brush);
  HGDIOBJ oldPen = SelectObject(mem, pen);
  RoundRect(mem, 0, 0, w - 1, h - 1, radius, radius);
  SelectObject(mem, oldBrush);
  SelectObject(mem, oldPen);
  DeleteObject(brush);
  DeleteObject(pen);

  // ⚠⚠ B1 复检实测（2026-10-12）：**GDI 绘制不会写 alpha 通道**。
  //   `RoundRect` 只改 RGB，DIB 里 4 字节的 alpha 仍保持我们 memset 的 0。
  //   而 `UpdateLayeredWindow(..., ULW_ALPHA)` 用 AC_SRC_ALPHA 时**按 alpha 决定可见度**：
  //   alpha=0 ⇒ **整窗全透明**（内容画了等于没画）。这正是"截图拍不到挂件"的真凶之一。
  //   （另一半真凶是上面 pptDst 传 {0,0} 把窗口搬到了左上角；两个缺陷叠加，
  //     表现完全一样：屏幕上什么都看不到。）
  //   修法：GDI 画完后，把**非纯黑**的像素 alpha 统一置为 255（占位图形是实心圆角矩形，
  //        没有半透明需求；真正的半透明留给 B4/B7a-2 的 D2D 渲染）。
  {
    unsigned char* p = static_cast<unsigned char*>(bits);
    const size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; ++i) {
      unsigned char* px = p + i * 4;
      if (px[0] || px[1] || px[2]) px[3] = 255;
    }
  }

  POINT ptPos{0, 0};
  SIZE sz{(LONG)w, (LONG)h};
  POINT ptSrc{0, 0};
  BLENDFUNCTION bf{};
  bf.BlendOp = AC_SRC_OVER;
  bf.SourceConstantAlpha = kPlaceholderAlpha;
  bf.AlphaFormat = AC_SRC_ALPHA;

  // ⚠⚠ B1 复检实测（2026-10-12）—— 这是一个**此前一直没被发现的产品级缺陷**：
  //   `UpdateLayeredWindow` 的 `pptDst` **非 NULL 时会连同位置一起设置**（MSDN 语义）。
  //   原实现恒传 `{0,0}`（注释还写着"位置由窗口自身决定"—— 那句是错的），
  //   于是**每一次重绘都把窗口搬回屏幕左上角 (0,0)**。
  //   实测证据：探针里 Create(pos=80,80) 之后窗口矩形立刻变成 (0,0)-(120,120)；
  //   全屏截图可见桌面，但挂件并不在用户/程序指定的位置（被按到左上角，压在桌面图标区）。
  //   修法：pptDst 传 **NULL** —— 只更新内容与尺寸，**不动位置**（位置由 CreateWindowEx /
  //   SetWindowPos 决定，这正是我们想要的语义）。
  BOOL ok = UpdateLayeredWindow(hwnd_, screen, nullptr, &sz, mem, &ptSrc, 0, &bf, ULW_ALPHA);
  if (!ok) {
    mf::Log::Error(std::wstring(L"FolderWindow: UpdateLayeredWindow 失败 err=") +
                   std::to_wstring(GetLastError()));
  }

  SelectObject(mem, old);
  DeleteObject(bmp);
  DeleteDC(mem);
  ReleaseDC(hwnd_, screen);
}

void FolderWindow::SavePosition(ConfigStore* store) const {
  if (!store) return;
  // 优先用持续记录的 lastPos_（窗口可能已销毁，GetWindowRect 会拿到 0,0）
  POINT pos{};
  bool have = false;
  if (hasLastPos_) {
    pos = lastPos_;
    have = true;
  } else if (hwnd_) {
    RECT r = rect();
    // 0,0 视为"不可信"（分层窗口未落位时会停在 0,0）
    if (r.left != 0 || r.top != 0) {
      pos = POINT{r.left, r.top};
      have = true;
    }
  }
  if (!have) return;

  store->cfg.lastMonitor = mf::MonitorDeviceName(hwnd_ ? hwnd_ : GetDesktopWindow());
  bool found = false;
  for (auto& [mon, p] : store->cfg.positions) {
    if (mon == store->cfg.lastMonitor) {
      p = Position{pos.x, pos.y};
      found = true;
      break;
    }
  }
  if (!found) {
    store->cfg.positions.emplace_back(store->cfg.lastMonitor, Position{pos.x, pos.y});
  }
}

void FolderWindow::RestorePosition(const ConfigStore& store) {
  if (!hwnd_) return;
  auto it = store.cfg.positions.end();
  for (auto i = store.cfg.positions.begin(); i != store.cfg.positions.end(); ++i) {
    if (i->first == store.cfg.lastMonitor) { it = i; break; }
  }
  if (it == store.cfg.positions.end() && !store.cfg.positions.empty()) {
    it = store.cfg.positions.begin();   // 缺省回落到第一份
  }
  if (it == store.cfg.positions.end()) return;

  int px = mf::DipToPx(kDipSize, dpi_);
  POINT pt{it->second.x, it->second.y};
  RECT work = mf::WorkAreaForPoint(pt);
  int x = it->second.x, y = it->second.y;
  if (x < work.left) x = work.left;
  if (y < work.top) y = work.top;
  if (x + px > work.right) x = work.right - px;
  if (y + px > work.bottom) y = work.bottom - px;
  SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool FolderWindow::HitTest(POINT ptScreen) const {
  if (!hwnd_) return false;
  RECT r = rect();
  return PtInRect(&r, ptScreen) != FALSE;
}

RECT FolderWindow::rect() const {
  RECT r{};
  if (hwnd_) GetWindowRect(hwnd_, &r);
  return r;
}

LRESULT CALLBACK FolderWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  FolderWindow* self = nullptr;
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    self = reinterpret_cast<FolderWindow*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  } else {
    self = reinterpret_cast<FolderWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }
  if (self) return self->OnMessage(msg, wp, lp);
  return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT FolderWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      show_ = true;
      ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
      // ⚠ 不在 WM_CREATE 里直接 UpdateLayeredWindow：此时窗口尚未完全建立，
      //    GetDC 可能拿到无效 DC（B1 实测 UpdateLayeredWindow 返回 ERROR_INVALID_PARAMETER）。
      //    这里仍是"创建流程走完后再补一次绘制"，但**首绘不再只依赖它** ——
      //    Create() 末尾会自己 ShowWindow + UpdateLayeredContent（见那里的说明）。
      PostMessageW(hwnd_, WM_APP + 10, 0, 0);
      return 0;

    case WM_APP + 10:   // 延迟首绘
      UpdateLayeredContent();
      return 0;

    case WM_WINDOWPOSCHANGED: {
      // 记录位置变化（供退出时持久化）。
      // B1 实测教训：若只在"退出前"读 GetWindowRect，窗口可能已被 WM_CLOSE 销毁 → 存到 0,0。
      //   改为在位置变化时持续记录，退出时用最后一次已知位置。
      auto* wpos = reinterpret_cast<WINDOWPOS*>(lp);
      if (wpos && !(wpos->flags & SWP_NOMOVE)) {
        lastPos_.x = wpos->x;
        lastPos_.y = wpos->y;
        hasLastPos_ = true;
      }
      return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    case WM_DPICHANGED: {
      ApplyDpiForWindow();
      // 系统给出建议矩形，直接采用可避免被 clamp 到不可见
      auto* suggested = reinterpret_cast<RECT*>(lp);
      if (suggested) {
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
      }
      UpdateLayeredContent();
      return 0;
    }

    case WM_PAINT:
      UpdateLayeredContent();
      ValidateRect(hwnd_, nullptr);
      return 0;

    case WM_ERASEBKGND:
      return 1;

    case WM_NCHITTEST:
      return HTCLIENT;

    case WM_CLOSE:
      // 不让任何外部 WM_CLOSE 直接销毁挂件：
      //   B1 实测教训 —— 若挂件被 WM_CLOSE 先销毁，退出路径里的 SavePosition 会读到 0,0。
      //   挂件的生命周期由 App 统一管理（App 先存位置、再 DestroyWindow）。
      mf::Log::Info(L"FolderWindow: 收到 WM_CLOSE，忽略（生命周期由 App 管理）");
      return 0;

    case WM_DESTROY:
      show_ = false;
      return 0;

    default:
      break;
  }
  return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace mf
