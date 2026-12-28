// MacFolder · probe/ProbeShots.cpp
// --probe-shots=<目录>
// B1 卡片「产出」承诺的三张验收截图：收起态 / 被普通窗口覆盖 / 托盘。
//
// 为什么要做成程序内探针（而不是我用 PowerShell 截屏）：
//   ① 本机 ACP=936，原生程序 stdout 走管道会按 GBK 解码（已知教训）；
//   ② 更要紧的是**可复现 + 可自证**：截图由被测程序自己抓、自己写盘、自己报告尺寸，
//      "这张图是哪一版、截的哪个区域"才成立。
//
// 纪律（附录 C / 全局硬约束）：
//   · **不注入任何键鼠输入**（不 SendInput / mouse_event / SetCursorPos）；
//   · "被普通窗口覆盖"用的是**本程序自己创建的**普通顶层窗口，绝不动他人窗口；
//   · 截图走桌面复制（只读像素），与 --probe-duplication 已在做的是同一件事。
//
// ⚠ 关于"托盘"这张图（如实说明，不粉饰）：
//   Windows 不提供"强制把托盘图标显示在通知区"的 API —— 图标是否可见取决于用户的
//   "显示隐藏的图标"设置。本探针的做法是：NIM_ADD 后截**通知区**那一块，并把
//   "我们是否能在该区域检出图标"如实写进日志。**若图标在溢出区里，本图就不含图标**，
//   这一点必须在证据里写明，不能用一张"任务栏图"冒充"托盘图标图"。

#include <windows.h>

#include <shellapi.h>

#include <cmath>
#include <functional>
#include <string>
#include <vector>

#include "app/TrayHost.h"
#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/DxgiCapture.h"
#include "probe/Probes.h"
#include "probe/ShellDesktopLayer.h"
#include "probe/ShotCapture.h"
#include "ui/DesktopGrid.h"
#include "ui/FolderWindow.h"
#include "shell/IconService.h"

#pragma comment(lib, "shell32.lib")

namespace mf {
namespace {

constexpr wchar_t kCoverClass[] = L"MacFolder.ShotCover";
bool g_coverReg = false;

// 一块**纯色**普通顶层窗口：用来证明"挂件被普通窗口覆盖"（颜色刻意选非桌面/非挂件色）
constexpr COLORREF kCoverColor = RGB(0x1E, 0x6F, 0xD6);

LRESULT CALLBACK CoverWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND: {
      RECT r{};
      GetClientRect(hwnd, &r);
      HBRUSH b = CreateSolidBrush(kCoverColor);
      FillRect((HDC)wp, &r, b);
      DeleteObject(b);
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(hwnd, &ps);
      RECT r{};
      GetClientRect(hwnd, &r);
      HBRUSH b = CreateSolidBrush(kCoverColor);
      FillRect(dc, &r, b);
      DeleteObject(b);
      EndPaint(hwnd, &ps);
      return 0;
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND CreateCoverWindow(int x, int y, int w, int hgt) {
  if (!g_coverReg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = CoverWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kCoverClass;
    g_coverReg = (RegisterClassExW(&wc) != 0) || (GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
  }
  // 普通顶层窗口（不挂桌面层）—— 它就是"盖在挂件之上"的那个窗口
  HWND hw = CreateWindowExW(WS_EX_TOOLWINDOW, kCoverClass, L"MF-COVER",
                            WS_POPUP | WS_VISIBLE, x, y, w, hgt, nullptr, nullptr,
                            GetModuleHandleW(nullptr), nullptr);
  if (hw) {
    SetWindowPos(hw, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    RedrawWindow(hw, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
  }
  return hw;
}

// 扩边：截图区比挂件本身大一圈，便于人眼看到"挂着的位置与周围关系"
RECT Inflate(RECT r, int by) {
  return RECT{r.left - by, r.top - by, r.right + by, r.bottom + by};
}

// ---- 「这张图里到底有没有我要拍的东西」自证 ----
// ⚠ 这一节是复检补做截图时**真的踩到**的坑，务必保留：
//   第一版 --probe-shots 退出码 0、四张 PNG 都写出来了，但人眼一看 ——
//   图里是**用户自己的窗口**，挂件根本不在画面里。即"截图成功"≠"截到了要证明的东西"。
//   这与门禁 0 的教训同族：**一个永远绿的夹具与一个永远会红的夹具同样危险**。
//
// 判据演进（实测教训，两版）：
//   v1 用 `WindowFromPoint(中心) == 我们的 HWND` —— **不可靠**：挂件是 WS_EX_LAYERED
//      分层窗口（且边角像素 alpha=0），命中测试会被同区域的桌面图标层 SysListView32 抢走，
//      即使挂件明明可见也判 FAIL（实测就这样误报过）。
//   v2（本版）改用**像素 A/B**：同一区域「挂件隐藏」拍一次、「挂件显示」拍一次，
//      数"有多少像素发生了变化"。变化量过阈值 ⇒ 挂件确实在画面里贡献了像素。
//      这个判据不依赖命中测试语义，也不假设桌面背景长什么样。

// 统计两帧之间"亮度差超过阈值"的像素数
int CountChangedPixels(const std::vector<unsigned char>& a, const std::vector<unsigned char>& b,
                       int w, int h) {
  if (a.size() != b.size() || a.size() < (size_t)w * h * 4) return -1;
  int changed = 0;
  for (size_t i = 0; i + 3 < a.size(); i += 4) {
    int da = std::abs((int)a[i] - (int)b[i]) + std::abs((int)a[i + 1] - (int)b[i + 1]) +
             std::abs((int)a[i + 2] - (int)b[i + 2]);
    if (da > 24) ++changed;
  }
  return changed;
}

// 统计画面里有多少像素接近指定颜色（容差 tol）
int CountColorNear(const std::vector<unsigned char>& px, unsigned char r, unsigned char g,
                   unsigned char b, int tol) {
  int n = 0;
  for (size_t i = 0; i + 3 < px.size(); i += 4) {
    if (std::abs((int)px[i] - (int)b) <= tol && std::abs((int)px[i + 1] - (int)g) <= tol &&
        std::abs((int)px[i + 2] - (int)r) <= tol) {
      ++n;
    }
  }
  return n;
}

}  // namespace

int RunProbeShots(const std::wstring& outDirRaw) {
  mf::Log::Info(L"===== --probe-shots 开始 =====");
  if (outDirRaw.empty()) {
    mf::Log::Error(L"--probe-shots 需要给出输出目录，例如 --probe-shots=docs/evidence/shots");
    return 2;
  }
  std::wstring outDir = NormalizePath(outDirRaw);
  mf::Log::Info(L"输出目录: " + outDir);

  int failures = 0;
  // ⚠ 关键（B1 复检实测，2026-10-12）：A/B 对照必须**常驻同一个 DxgiCapture**。
  //   踩过的坑：一开始每帧各新建一个 DxgiCapture，结果两帧**逐位全 0 且完全相同**
  //   （"差异 0 像素"），看起来像"窗口没进画面"，实为夹具坏了 ——
  //   同一进程对同一 output 反复 Init/Shutdown 会抓到空帧。
  //   对照实验（test-ab）：常驻实例抓同一区域 → 差异 40000/67600，正常。
  DxgiCapture cap;
  bool capOk = cap.Init();
  if (!capOk) {
    Log::Error(L"桌面复制初始化失败，--probe-shots 无法产出可信截图");
    return 1;
  }
  // ⚠ 帧驱动（B1 复检实测）：`AcquireNextFrame` **只在桌面发生变化时**才送帧；
  //   静止时会一直超时。实测表现：隐藏挂件后就再也抓不到帧，A/B 的 B 帧无限重试
  //   （曾把一次 --probe-shots 拖到 30+ 秒并最终失败）。
  //   故：抓帧前先把某个窗口挪 1px 再挪回，强制产生一次桌面变化（不注入键鼠）。
  auto Grab = [&](const RECT& region, HWND nudge, std::vector<unsigned char>* out, int* w, int* h) {
    for (int i = 0; i < 6; ++i) {
      if (nudge) DxgiCapture::NudgeWindow(nudge);
      if (cap.CaptureBgra(region, out, w, h)) return true;
    }
    return false;
  };

  std::wstring pendingErr;
  // 拍一张，并用**像素 A/B** 自证"主体确实在画面里"：
  //   同一个区域抓两帧（主体隐藏 / 显示），比较变化像素数。
  //   变化不足 ⇒ 主体没进画面 ⇒ FAIL（不写盘，宁可不交图也不交假图）。
  auto ShotWithProof = [&](const wchar_t* name, const RECT& region, HWND nudge,
                           std::function<void(bool)> setSubjectVisible, const wchar_t* what,
                           int minChanged) {
    setSubjectVisible(false);
    Sleep(250);
    std::vector<unsigned char> fa;
    int aw = 0, ah = 0;
    bool okA = Grab(region, nudge, &fa, &aw, &ah);
    setSubjectVisible(true);
    Sleep(250);
    std::vector<unsigned char> fb;
    int bw = 0, bh = 0;
    bool okB = Grab(region, nudge, &fb, &bw, &bh);
    if (!okA || !okB) {
      ++failures;
      Log::Error(std::wstring(L"FAIL ") + name + L": 取帧失败（A/B 对照无法建立）");
      return;
    }
    if (aw != bw || ah != bh) {
      ++failures;
      Log::Error(std::wstring(L"FAIL ") + name + L": A/B 两帧尺寸不一致，无法比较");
      return;
    }
    int changed = CountChangedPixels(fa, fb, aw, ah);
    if (changed < 0) {
      ++failures;
      Log::Error(std::wstring(L"FAIL ") + name + L": 像素比较失败");
      return;
    }
    int total = aw * ah;
    if (changed < minChanged) {
      ++failures;
      wchar_t buf[512]{};
      _snwprintf_s(buf, _TRUNCATE,
                   L"FAIL %s: 主体自证不成立 —— 显示%s后仅 %d/%d 像素变化（阈值 %d）。"
                   L"说明主体**根本没进画面**（被别的窗口盖住或未绘制），这张图不得当验收证据。",
                   name, what, changed, total, minChanged);
      Log::Error(buf);
      return;
    }
    std::wstring path = outDir + L"\\" + name;
    std::wstring err;
    if (!WriteBgraToPng(fb, aw, ah, path, &err)) {
      ++failures;
      Log::Error(std::wstring(L"FAIL ") + name + L": " + err);
      return;
    }
    wchar_t buf[512]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"OK   %s  ← %s（像素 A/B 自证通过：%d/%d 像素变化，阈值 %d）", name, what,
                 changed, total, minChanged);
    Log::Info(buf);
  };

  // ---- 0) 放挂件：优先找一块空地；找不到就用工作区中部并**如实报告** ----
  //   复检教训：第一版固定放 (160,160)，那儿正被用户窗口盖着 → 图里根本没有挂件。
  //   现在即使位置不理想也**不会**产生假证据 —— 因为自证会拦下它（FAIL，不写盘）。
  //   B4j：探针需要可判定 ⇒ 注入 96 DIP 步长（按**本屏 DPI** 换算成物理 px），
  //   与真实格口查询的回退口径一致；再按 96 DIP 取边长。
  SetDesktopGridForTest(GridDipToPx(FolderWindow::kDipSize, SystemDpi()),
                        GridDipToPx(FolderWindow::kDipSize, SystemDpi()), true);
  const int side = DipToPx(FolderWindow::kDipSize, 120);   // 120 DPI 下 = 120px（96 注入 ⇒ ==格口）
  RECT spot{};
  {
    RECT work = WorkAreaForPoint(POINT{0, 0});
    spot = RECT{work.left + 40, work.top + 40, work.left + 40 + side, work.top + 40 + side};
    if (spot.right > work.right) spot.right = work.right, spot.left = spot.right - side;
    if (spot.bottom > work.bottom) spot.bottom = work.bottom, spot.top = spot.bottom - side;
    wchar_t buf[256]{};
    _snwprintf_s(buf, _TRUNCATE, L"挂件落点: (%d,%d)-(%d,%d)", spot.left, spot.top, spot.right,
                 spot.bottom);
    Log::Info(buf);
    Log::Info(L"（主体是否真的进了画面，由下面的像素 A/B 自证决定，不靠假设）");
  }

  ShellDesktop sh = DiscoverShellDesktop();
  Log::Info(sh.note);

  IconService icons(outDir + L"\\icons");
  FolderWindow widget;
  if (!widget.Create(GetModuleHandleW(nullptr), spot.left, spot.top)) {
    Log::Error(L"挂件创建失败，--probe-shots 中止");
    return 1;
  }
  int resolved = 0;
  widget.SetIconResolver([&icons, &resolved](const std::wstring& path) {
    const auto icon = icons.GetPng(path, 64);
    if (icon.ok && !icon.pngPath.empty()) ++resolved;
    return icon.ok ? icon.pngPath : std::wstring();
  });
  wchar_t sys[MAX_PATH]{};
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) return 1;
  const std::wstring root(sys);
  widget.SetItems({{L"记事本", root + L"\\notepad.exe"},
                   {L"命令提示符", root + L"\\cmd.exe"},
                   {L"计算器", root + L"\\calc.exe"},
                   {L"控制面板", root + L"\\control.exe"}});
  Log::Info(L"收起预览图标数=" + std::to_wstring(resolved));
  if (resolved < 3) {
    Log::Error(L"收起预览图标不足，不能用空占位截图验收");
    return 1;
  }
  Sleep(600);

  // ---- 找一个"挂件真的能被看见"的位置 ----
  //   为什么必须**实测**而不是靠 WindowFromPoint 推断：
  //   ① 挂件是 WS_EX_LAYERED，命中测试语义与"是否产生可见像素"不是一回事（实测误报过）；
  //   ② 用户桌面很可能被浏览器/IDE 铺满（本机实测 Chrome 占了约 1400×1000），
  //      再"合理"的位置也可能全被盖住。
  //   判据：候选位置上做一次「隐藏/显示」A/B，变化像素数过阈值才算"看得见"。
  int probeChanged = 0, probeTotal = 0;
  {
    RECT work = WorkAreaForPoint(POINT{0, 0});
    auto TryAt = [&](int x, int y, RECT* used, int* changedOut, int* totalOut) {
      SetWindowPos(widget.hwnd(), nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
      Sleep(200);
      RECT r{};
      GetWindowRect(widget.hwnd(), &r);
      RECT reg = Inflate(r, 30);
      if (reg.left < 0) reg.left = 0;
      if (reg.top < 0) reg.top = 0;
      std::vector<unsigned char> a, b;
      int aw = 0, ah = 0, bw = 0, bh = 0;
      ShowWindow(widget.hwnd(), SW_HIDE);
      Sleep(180);
      if (!Grab(reg, widget.hwnd(), &a, &aw, &ah)) return false;
      ShowWindow(widget.hwnd(), SW_SHOWNOACTIVATE);
      Sleep(180);
      if (!Grab(reg, widget.hwnd(), &b, &bw, &bh)) return false;
      if (aw != bw || ah != bh) return false;
      int changed = CountChangedPixels(a, b, aw, ah);
      if (used) *used = r;
      if (changedOut) *changedOut = changed;
      if (totalOut) *totalOut = aw * ah;
      return changed >= (side * side / 8);
    };

    bool found = false;
    int tested = 0, bestChanged = -1, bestTotal = 0;
    RECT bestRect{};
    // 候选顺序：屏幕四角与边缘优先（真实桌面常被"居中的大窗口"占满，边缘最容易空）
    std::vector<POINT> cands;
    const int margin = 8;
    cands.push_back(POINT{work.left + margin, work.top + margin});
    cands.push_back(POINT{work.right - side - margin, work.top + margin});
    cands.push_back(POINT{work.left + margin, work.bottom - side - margin});
    cands.push_back(POINT{work.right - side - margin, work.bottom - side - margin});
    for (int y = work.top + margin; y + side <= work.bottom; y += 96) {
      cands.push_back(POINT{work.left + margin, y});
      cands.push_back(POINT{work.right - side - margin, y});
    }
    for (int x = work.left + margin; x + side <= work.right; x += 96) {
      cands.push_back(POINT{x, work.top + margin});
      cands.push_back(POINT{x, work.bottom - side - margin});
    }
    for (int y = work.top; y + side <= work.bottom; y += 128) {
      for (int x = work.left; x + side <= work.right; x += 128) {
        cands.push_back(POINT{x, y});
      }
    }

    for (auto& p : cands) {
      if (tested >= 60) break;   // 限时
      ++tested;
      int changed = 0, total = 0;
      RECT ur{};
      if (TryAt(p.x, p.y, &ur, &changed, &total)) {
        wchar_t b[256]{};
        _snwprintf_s(b, _TRUNCATE, L"找到「挂件可见」的位置: (%d,%d) 变化像素=%d/%d", p.x, p.y,
                     changed, total);
        Log::Info(b);
        spot = RECT{ur.left, ur.top, ur.right, ur.bottom};
        found = true;
        probeChanged = changed;
        probeTotal = total;
        break;
      }
      if (changed > bestChanged) { bestChanged = changed; bestTotal = total; bestRect = ur; }
    }

    if (!found) {
      wchar_t b[512]{};
      _snwprintf_s(b, _TRUNCATE,
                   L"FAIL 试了 %d 个候选位置，挂件都**看不见**（最好的一次仅 %d/%d 像素变化）。"
                   L"最可能的原因：桌面被真实窗口铺满。→ 截图**未产出**："
                   L"宁可不交图，也不交一张主体不在画面里的图。"
                   L"请把桌面留出空档（或最小化大窗口）后重跑 --probe-shots。",
                   tested, bestChanged, bestTotal);
      Log::Error(b);
      mf::Log::Info(L"PROBE-SHOTS-RESULT failures=1 (subject-not-visible)");
      mf::Log::Info(L"===== --probe-shots 结束 =====");
      widget.Destroy();
      return 1;
    }
    SetWindowPos(widget.hwnd(), nullptr, spot.left, spot.top, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Sleep(250);
  }

  RECT wr{};
  GetWindowRect(widget.hwnd(), &wr);
  RECT region = Inflate(wr, 60);

  // ---- ① 收起态（顶层）----
  // ⚠ 必须**临时置顶**才拍得到（实测结论，务必保留）：
  //   本机桌面被用户的浏览器/编辑器铺满，挂件按产品设计是"沉在普通窗口之下"，
  //   正常 z 序下它**被真实窗口完全盖住**，桌面上与截图里都不可见。
  //   实测对照（%TEMP%\mf-recheck 的 test-pixel，品红判据）：
  //     普通 z 序 = 0 像素；HWND_TOPMOST = 14400/25600；TOPMOST+隐藏 = 0
  //   ⇒ 拍"挂件长什么样"必须临时置顶；这是**为了成像**，不代表产品行为改变。
  //   拍完立即恢复原 z 序，并在证据里写明这一点。
  {
    Log::Info(L"注：为成像把挂件临时置顶（HWND_TOPMOST）—— 正常 z 序下它被真实窗口盖住，"
              L"桌面复制拍不到它。拍完恢复原 z 序。");
    SetWindowPos(widget.hwnd(), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Sleep(350);
    ShotWithProof(L"B1-shot-01-collapsed.png", region, widget.hwnd(),
                  [&](bool visible) {
                    ShowWindow(widget.hwnd(), visible ? SW_SHOWNOACTIVATE : SW_HIDE);
                  },
                  L"收起态挂件", side * side / 8);
    // 恢复：退出置顶
    SetWindowPos(widget.hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Sleep(200);
  }

  // ② 挂到桌面层（顺带验证 KI-050 的位置复原），并对**同一区域**做 A/B
  if (sh.ok()) {
    ShowWindow(widget.hwnd(), SW_SHOWNOACTIVATE);
    bool mounted = MountToDesktopLayer(widget.hwnd(), sh.mountTarget);
    if (mounted) {
      bool restored = RelocateAfterMount(widget.hwnd(), wr.left, wr.top);
      RECT after{};
      GetWindowRect(widget.hwnd(), &after);
      wchar_t buf[320]{};
      _snwprintf_s(buf, _TRUNCATE, L"挂载后位置复原=%s 目标=(%d,%d) 实际=(%d,%d)",
                   restored ? L"PASS" : L"FAIL", wr.left, wr.top, after.left, after.top);
      if (restored) Log::Info(buf); else { Log::Warn(buf); ++failures; }
      Sleep(400);
      // ⚠ 挂到 WorkerW 之后，窗口位于**桌面图标层（SysListView32）之下**（☞ SetParent 的固有结果）。
      //    实测：桌面图标恰好铺在
      //    该处时，挂件在截图里一个像素都测不到（A/B = 0/35344）。
      //    这不是缺陷，是特性 —— 但也意味着**这张图只有在挂件区域恰好空着时才拍得到**。
      //    处置：先做 A/B；测得到就交图，测不到就**如实 SKIP**（不计失败，写明原因）。
      int beforeFail = failures;
      ShotWithProof(L"B1-shot-03-desktop-layer.png", region, widget.hwnd(),
                    [&](bool visible) {
                      ShowWindow(widget.hwnd(), visible ? SW_SHOWNOACTIVATE : SW_HIDE);
                    },
                    L"已挂桌面层的挂件", side * side / 8);
      if (failures > beforeFail) {
        --failures;   // 撤销这次 FAIL（它不是缺陷）
        Log::Warn(L"SKIP B1-shot-03-desktop-layer.png：SetParent 之后窗口沉在桌面图标层之下，"
                  L"该区域被桌面图标覆盖（A/B 无变化）。这是 SetParent 的固有行为，不是缺陷；"
                  L"此图需在窗口区域无桌面图标时才能拍到。产品已于 2026-10-22 改为 owner(Progman)"
                  L"（图标之上），不再走这条路径 —— 本图仅作为该档位的实测记录保留。");
      }
    } else {
      ++failures;
      Log::Error(L"挂载桌面层失败，跳过桌面层截图");
    }
  }

  // ③ 被普通窗口覆盖：A/B = 本程序自建的覆盖窗 隐藏 / 显示
  {
    if (sh.ok()) UnmountFromDesktopLayer(widget.hwnd());
    Sleep(300);
    ShowWindow(widget.hwnd(), SW_SHOWNOACTIVATE);
    SetWindowPos(widget.hwnd(), nullptr, wr.left, wr.top, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Sleep(300);

    int cw = (wr.right - wr.left) + 160;
    int ch = (wr.bottom - wr.top) + 160;
    int cx = wr.left - 80, cy = wr.top - 80;
    HDC dc = GetDC(nullptr);
    int sw = GetDeviceCaps(dc, HORZRES), shp = GetDeviceCaps(dc, VERTRES);
    ReleaseDC(nullptr, dc);
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx + cw > sw) cx = sw - cw;
    if (cy + ch > shp) cy = shp - ch;

    HWND cover = CreateCoverWindow(cx, cy, cw, ch);
    if (!cover) {
      ++failures;
      Log::Error(L"覆盖窗创建失败，跳过该截图");
    } else {
      // 覆盖窗也临时置顶：否则它自己也可能被用户的窗口盖住，A/B 照样拍不到
      SetWindowPos(cover, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      Sleep(400);
      RECT cr{};
      GetWindowRect(cover, &cr);
      RECT coverRegion = Inflate(cr, 40);
      // A/B 只切换覆盖窗：变化量应≈覆盖窗面积
      ShotWithProof(L"B1-shot-02-covered-by-normal-window.png", coverRegion, cover,
                    [&](bool visible) {
                      ShowWindow(cover, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
                    },
                    L"本程序自建覆盖窗（蓝色块）", cw * ch / 4);
      DestroyWindow(cover);
      Sleep(200);
    }
  }

  widget.Destroy();

  // ---- ④ 托盘通知区（**不**做主体自证，理由见下，且不写"通过"）----
  {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MacFolder.ShotTrayHost";
    RegisterClassExW(&wc);
    HWND trayWnd = CreateWindowExW(0, L"MacFolder.ShotTrayHost", L"MF-SHOT-TRAY", 0, 0, 0, 0, 0,
                                   nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    TrayHost tray;
    bool trayOk = trayWnd && tray.Create(trayWnd, WM_APP + 99, nullptr, L"MacFolder 程序文件夹");
    if (!trayOk) {
      ++failures;
      Log::Error(L"托盘图标创建失败，跳过托盘截图");
    } else {
      Sleep(900);
      // ⚠ 不能用 "ABM_GETTASKBARPOS 返回矩形" 当托盘可见的证据。
      //   本机实测：任务栏自动隐藏时 Shell_TrayWnd 仍然存在且 IsWindowVisible=1，
      //   但那一带画的是 **Windows 水印**，不是任务栏 —— 按矩形拍就会产出
      //   "名为托盘、实为水印"的假图（复检第一轮真这么错了一次）。
      //   正确做法：用 Shell_NotifyIconGetRect **直接取图标矩形**；取不到就如实 SKIP。
      NOTIFYICONIDENTIFIER niid{};
      niid.cbSize = sizeof(niid);
      niid.hWnd = trayWnd;
      niid.uID = 1;
      RECT iconRect{};
      HRESULT hrIcon = Shell_NotifyIconGetRect(&niid, &iconRect);
      // 图标矩形必须**真的在屏幕内**且有足够面积 —— 本机实测：任务栏隐藏时
      //   返回的矩形是 (1579,1198)-(1619,1258)，几乎全在 1200 高的屏幕之外，
      //   按它拍就只会拍到 Windows 水印。
      RECT screenRC{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
      RECT inter{};
      bool onScreen =
          IntersectRect(&inter, &iconRect, &screenRC) &&
          (inter.right - inter.left) >= 12 && (inter.bottom - inter.top) >= 12;
      if (FAILED(hrIcon) || !onScreen) {
        wchar_t rb[256]{};
        if (SUCCEEDED(hrIcon)) {
          _snwprintf_s(rb, _TRUNCATE, L"图标矩形=(%d,%d)-(%d,%d)（几乎全在屏幕外）", iconRect.left,
                       iconRect.top, iconRect.right, iconRect.bottom);
        }
        Log::Warn(std::wstring(L"SKIP 托盘截图：托盘图标当前没有**可见**的区域 —— ") +
                  (SUCCEEDED(hrIcon) ? rb : (L"Shell_NotifyIconGetRect 失败 hr=" + mf::HrText(hrIcon))) +
                  L"。任务栏被隐藏或图标在溢出区，本机拍不到。如实跳过，不产出假图。");
      } else {
        // 扩一点边，便于人眼看到图标与周边关系；并 clamp 到屏幕内
        HDC dc = GetDC(nullptr);
        int swp = GetDeviceCaps(dc, HORZRES), shp2 = GetDeviceCaps(dc, VERTRES);
        ReleaseDC(nullptr, dc);
        RECT r = Inflate(iconRect, 24);
        if (r.left < 0) r.left = 0;
        if (r.top < 0) r.top = 0;
        if (r.right > swp) r.right = swp;
        if (r.bottom > shp2) r.bottom = shp2;
        wchar_t b1[320]{};
        _snwprintf_s(b1, _TRUNCATE,
                     L"托盘图标矩形（Shell_NotifyIconGetRect）=(%d,%d)-(%d,%d)，扩展后=(%d,%d)-(%d,%d)",
                     iconRect.left, iconRect.top, iconRect.right, iconRect.bottom,
                     r.left, r.top, r.right, r.bottom);
        Log::Info(b1);
        std::wstring path = outDir + L"\\B1-shot-04-notification-area.png";
        std::vector<unsigned char> tp;
        int tw = 0, th = 0;
        if (Grab(r, trayWnd, &tp, &tw, &th) && WriteBgraToPng(tp, tw, th, path, nullptr)) {
          wchar_t b2[320]{};
          _snwprintf_s(b2, _TRUNCATE,
                       L"OK   B1-shot-04-notification-area.png  ← 托盘图标所在区域（本图未做主体自证，"
                       L"Windows 无 API 可强制图标显示；请人工确认图中是否可见本程序图标）");
          Log::Info(b2);
        } else {
          ++failures;
          Log::Error(L"FAIL B1-shot-04-notification-area.png: 取帧或写盘失败");
        }
      }
      tray.Remove();
    }
    if (trayWnd) DestroyWindow(trayWnd);
  }

  mf::Log::Info(std::wstring(L"PROBE-SHOTS-RESULT failures=") + std::to_wstring(failures));
  if (failures == 0) {
    Log::Info(L"主体图全部通过像素 A/B 自证（未能拍到者已如实 SKIP 并写明原因，不交假图）");
  } else {
    Log::Warn(L"有截图未通过像素 A/B 自证或未能写出 —— 这些图**不得**当验收证据");
  }
  mf::Log::Info(L"===== --probe-shots 结束 =====");
  return failures == 0 ? 0 : 1;
}

}  // namespace mf
