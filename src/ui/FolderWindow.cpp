#include "ui/FolderWindow.h"
#include "b5/DropCopyService.h"
#include "b5/ItemStorage.h"
#include "b5/OleDrop.h"
#include "b5/UndoStack.h"

#include "shell/ProcessWatcher.h"
#include <d3d11.h>   // G4：背板上传/玻璃 RTV
#include "ui/GlassShader.h"

#include "capture/CaptureService.h"
#include "ui/BubbleWindow.h"   // B7b-3b/3c：自绘气泡（tooltip / 操作反馈）
#include "ui/Material.h"
#include "ui/DesktopBackdrop.h"   // D77：桌面宿主快照背板（不读屏、不设 WDA）
#include "ui/Theme.h"   // iOS 26（2026-10-22）：玻璃令牌（模糊/饱和度的唯一真源）

#include <dwmapi.h>
#include <windowsx.h>   // GET_X_LPARAM / GET_Y_LPARAM

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "ui/DesktopGrid.h"    // B4i：桌面网格步长（只读查询）
#include "ui/LayoutEngine.h"   // B4i：SnapAnchorToGrid 纯函数

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdi32.lib")

#include "ui/FolderWindow/Internal.h"
namespace mf {
using namespace folder_detail;

bool FolderWindow::sDCompEnabled_ = false;   // G2：DComp 呈现开关（--dcomp）
namespace {

constexpr wchar_t kClassName[] = L"MacFolder.FolderWidget";

bool g_classRegistered = false;

void RegisterClassOnce(HINSTANCE hInst) {
  if (g_classRegistered) return;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  // ---- KI-235（2026-10-27）：`CS_HREDRAW | CS_HREDRAW` 是把 CS_VREDRAW 写成了重复项 ----
  //   后果：纵向改变尺寸时不整窗重画。本窗口是 ULW 自绘（每帧整幅提交），所以当前没有
  //   可见缺陷；但它是**潜在**的（一旦有人加 WM_PAINT 局部绘制就会露出来），且属于明显笔误。
  wc.style = CS_HREDRAW | CS_VREDRAW;
  // 2026-12-20：`WndProc` 是 private 静态成员，自由函数不能直接取它的地址（MSVC 14.52 起报 C2248）。
  //   改走类内的窄口 `WndProcForRegister()`，语义与原来完全一致。
  wc.lpfnWndProc = FolderWindow::WndProcForRegister();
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
    mf::Log::Error(std::wstring(L"FolderWindow: RegisterClassExW 失败 err=") +
                   mf::HrText(HRESULT_FROM_WIN32(e)));
  }
}

}  // namespace

// ---- D54：DWM 合成刷新周期（ms）；0 = 查询失败 ----
// 定义放在匿名命名空间**之外**（成员函数定义必须出现在**包围**其类命名空间的命名空间里，
//   `mf::<anon>` 并不包围 `mf` —— 放进匿名命名空间在 MSVC 上通常也能编过，但不合规，不留这种坑）。
// 探针用它把"节拍对不对"判在**本机真实刷新率**上，而不是把 120Hz 写死
//   （60Hz 机器上正确的帧间隔是 16.67ms —— 写死 120Hz 的断言会"在别的机器上永远红"）。
#ifdef MF_WITH_PROBES
double FolderWindow::CompositionRefreshPeriodMsForTest() {
  DWM_TIMING_INFO ti{};
  ti.cbSize = sizeof(ti);
  if (FAILED(DwmGetCompositionTimingInfo(nullptr, &ti))) return 0.0;
  LARGE_INTEGER f{};
  QueryPerformanceFrequency(&f);
  if (f.QuadPart <= 0 || ti.qpcRefreshPeriod == 0) return 0.0;
  return (double)ti.qpcRefreshPeriod * 1000.0 / (double)f.QuadPart;
}
#endif

bool FolderWindow::Create(HINSTANCE hInst, int x, int y) {
  hInst_ = hInst;
  RegisterClassOnce(hInst);
  if (!g_classRegistered) {
    mf::Log::Error(L"FolderWindow: 窗口类未注册成功，CreateWindowExW 必然失败");
    return false;
  }

  // ---- 2026-10-20 晚：**已删除 B7d 的 `MF_SPRING_ZETA` 试验注入** ----
  //   曾在此处用环境变量改写弹簧阻尼比 ζ（只为 B7d 的 A/B 实测而加）。
  //   用户明确要求"弹性改回去"⇒ 该通道整体移除，弹簧参数**只由
  //   `Animator::SpringConfig` 的默认值决定**（2026-10-20 定稿：k=170 / c=26.08 / m=1
  //   ⇒ ζ=1.00012 **临界阻尼**、零过冲；更早的 D42 是 c=20.86 ⇒ ζ=0.800、过冲 1.52%）。
  //   这里不再读任何环境变量，也没有任何覆盖路径。
  //   ⚠ 留痕以免后人再加：`SetSpringForTest()` 是**测试专用**入口，产品路径不得调用。

  dpi_ = mf::SystemDpi();

  // ---- B4j：吸附格口（anchor 基准）----
  //   查询失败自动回退 96 DIP（旧契约），fromShell 如实记录。
  //   查询是只读 + 带超时的（DesktopGrid 契约），进程内有缓存，失败不重试。
  //   ⚠ 返回值是"是否 fromShell"，**尺寸**必须从 outPx 参数拿（首版实测踩过：误把
  //     返回值当尺寸 → 窗口建成 1×1px，--test-widget 16 条断言当场报红拦下）。
  {
    int pxQueried = 0;
    collapsedFromShell_ = mf::QueryWidgetIconSizePx(dpi_, &pxQueried, &collapsedFromShell_);
    collapsedPx_ = pxQueried;
  }
  // ---- B4k（D23）：块 = 桌面图标**图形**尺寸（比格口小）----
  //   注册表 IconSize 只读；失败回退 48 DIP。块与格口分离的理由见头文件。
  {
    int pxQueried = 0;
    blockFromRegistry_ = mf::QueryDesktopIconGraphicSizePx(dpi_, &pxQueried, &blockFromRegistry_);
    blockPx_ = pxQueried;
  }

  // 初始位置做一次工作区 clamp —— 用**吸附格口边长**（拖动/夹取的边界语义不变）。
  //   与拖动路径共用同一个夹取函数，保证"屏幕边界概念"只有一处实现。
  //   B4i：首次启动即对齐桌面网格（决策 D-d 的一半 —— 初始位置也吸附）
  const int iconPx0 = collapsedPx_;
  {
    POINT want{x, y};
    const RECT wk = mf::WorkAreaForPoint(want);
    const POINT c = fixedMode_ ? ClampAnchorToWorkArea(want, iconPx0, wk)
                               : SnapThenClamp(want, iconPx0, wk);
    x = c.x;
    y = c.y;
  }

  // B4 切片 3：**先用收起态包围盒（块+标签）估算建窗**，随后 RelayoutAndRedraw() 按包围盒改尺寸。
  //   原因：CreateWindowExW 的位置/尺寸在分层窗口上最稳；而"展开态包围盒"依赖
  //   LayoutEngine（需要 DPI + 工作区），彼时窗口已存在、DpiForWindow 更可信。
  //   B4k：初值 = 块边长（标签会把包围盒向下加高，Relayout 会再改，不在这里精算）。
  int px = blockPx_;

  // ---- 层级定位（2026-10-22 定稿）：**桌面图标之上** ----
  //   桌面图标（SHELLDLL_DefView 里的 SysListView32）是桌面窗口的**子窗口** ⇒
  //   普通顶层窗口天然就落在图标之上，**不需要任何层级 hack**。
  //   ⚠ 不要 HWND_BOTTOM：Progman/WorkerW 覆盖全屏，落到它下面 = 真机一个像素都看不到
  //     （"程序跑起来了、日志正常、屏幕上就是没有"）。
  //   ⚠ 也**先不要**把 Progman 传成 owner(hWndParent) 来"钉在桌面之上"：owner 销毁时
  //     owned 窗口会被连带销毁 ⇒ explorer 重启就把挂件带走了，而本项目**没有**
  //     TaskbarCreated 重建路径。要加这层保险，前提是重建先做成可反复执行的路径。
  // ⚠ ex-style 必须与呈现路径**配套**：NOREDIRECTIONBITMAP 配 DComp（G1 已证明可见），
  //   LAYERED 配 ULW —— 错配 = 窗口既没有 redirection bitmap 又没有 DComp 内容 = 不可见
  //   （G2 首轮实测：开关关了样式没跟着回退 ⇒ 首绘帧数 0，全门禁连崩 5 条）。
  const UINT exStyle = DCompPresentationEnabled()
                           ? (WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)
                           : (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
  wchar_t pre[256]{};
  _snwprintf_s(pre, _TRUNCATE,
               L"FolderWindow: 准备 CreateWindowExW cls=%s hInst=%p pos=(%d,%d) size=%d ex=0x%08IX style=0x%08IX",
               kClassName, (void*)hInst, x, y, px, (UINT_PTR)exStyle, (UINT_PTR)WS_POPUP);
  mf::Log::Info(pre);

  hwnd_ = CreateWindowExW(
      // ---- G2（2026-10-23）：D64 的退回已解封 —— `--probe-dcomp-show` 10/10 证明
      //      NOREDIRECTIONBITMAP + DComp 像素真实上屏（含逐像素 alpha 圆角），
      //      且与 ULW 对照窗逐像素同效。当初"真机不可见"的真凶是
      //      PresentContent 用 UpdateSubresource 直写虚拟化 surface（静默丢弃），
      //      见 CompositionHost.cpp 的 staging 修复记录。
      exStyle,
      kClassName, L"MacFolder",
      WS_POPUP,
      x, y, px, px,
      nullptr, nullptr, hInst, nullptr);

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
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  copies_ = std::make_unique<b5::DropCopyService>([window = hwnd_] {
    PostMessageW(window, kDropReadyMessage, 0, 0);
  });
  createMs_ = anim_.Now();

  // ---- D77b（2026-10-25）：宿主快照异步执行器 ----
  //   起不来就退回 hasBg=false 的保底形态（记 Warn，不静默）——纯观感降级，不影响功能。
  desktopSvc_ = std::make_unique<DesktopBackdropService>();
  {
    std::wstring serr;
    if (!desktopSvc_->Start(hwnd_, kBackdropMsg, &serr)) {
      Log::Warn(L"D77b: 快照线程启动失败（玻璃退回无背板形态）: " + serr);
      desktopSvc_.reset();
    }
  }

  // ---- G2（2026-10-23）：DComp 呈现层，**仅 `--dcomp` 时启用**（默认 ULW，见头文件说明）----
  if (DCompPresentationEnabled()) {
    comp_ = std::make_unique<CompositionHost>();
    std::wstring cerr2;
    if (!comp_->Init(hwnd_, &cerr2)) {
      Log::Warn(L"FolderWindow: DComp 初始化失败，退回 ULW 路径: " + cerr2);
      comp_.reset();
    } else {
      Log::Info(L"FolderWindow: DComp 呈现层已启用（--dcomp）");
      // G4：GPU 玻璃用**私有设备**。DComp 绑定设备上直接渲染触发 DEVICE_RESET
      //   （实测 0x887A0020，SEH 定位 d3d11.dll AV）⇒ 渲染与呈现分设备，桥接走 CPU 字节。
      std::wstring gerr2;
      if (!gpu_.Init(&gerr2)) {
        Log::Warn(L"FolderWindow: GpuGlass 初始化失败（玻璃层退回内容层）: " + gerr2);
      }
      // ---- G2 节拍实验：DComp 模式停用 DwmFlush 配帧 ----
      //   DwmFlush 等"下一次合成完成"，而 DComp Commit 本身就是合成触发器：
      //   实测两者叠加会把循环锁在 2×vsync（工作 6.5ms + 合成完成 ε≈2ms > 8.33ms 周期，
      //   每帧错过一个边界）。DComp 原生节拍 = Commit 直接触发合成，不再等 flush。
      dwmFlushDisabled_ = true;
    }
  }

  // ---- 2026-10-22 19:02：**桌面层挂载已整体移除**（用户裁定「改成图标上」）----
  //   旧实现：`MountToDesktopLayer(hwnd_)` = SetParent 到桌面那个 WorkerW，
  //   落点＝壁纸之上、**图标之下**（ProbeShots 的 B1-shot-03 实测：该处被桌面图标铺满时
  //   挂件在抓帧里一个像素都测不到，A/B = 0/35344）。现在改用 owner(Progman) 落在图标之上。
  //   代价（用户已接受）：Win+D / 点桌面不再"赶不走"它，会跟着一起隐藏。
  //   ⚠ 别再搬回来：一旦 SetParent，窗口坐标变成 WorkerW 客户区坐标，而拖动路径
  //     （WM_MOUSEMOVE 里 ClientToScreen + SetWindowPos）用的是屏幕坐标 ——
  //     单屏等价，多显示器（主屏不在虚拟桌面最左）会整体错位。

  lastPos_.x = x;
  lastPos_.y = y;
  hasLastPos_ = true;
  if (fixedMode_) {
    expanded_ = true;
    if (desktopSvc_) desktopSvc_->SetExpanded(true);
  }

  ApplyDpiForWindow();

  // B1 复检教训（务必保留）：首绘必须在 Create() 内完成，不能只依赖 WM_APP+10 ——
  //   任何不走消息循环的调用方（探针/测试/--test-*）会拿到"无内容且不可见"的窗口。
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  RelayoutAndRedraw();

  if (fixedMode_) {
    RECT travel = layout_.widget;
    travel.left = (std::min)(travel.left, layout_.panel.left);
    travel.top = (std::min)(travel.top, layout_.panel.top);
    travel.right = (std::max)(travel.right, layout_.panel.right);
    travel.bottom = (std::max)(travel.bottom, layout_.panel.bottom);
    StopBackdropCapture();
    StartBackdropCapture(travel);
    StartProcessPolling();
  }

  mf::Log::Info(std::wstring(L"FolderWindow: 已创建 ") + std::to_wstring(px) + L"px @ dpi=" +
                std::to_wstring(dpi_) + L" pos=(" + std::to_wstring(x) + L"," + std::to_wstring(y) +
                L") blockFromRegistry=" + (blockFromRegistry_ ? L"1" : L"0") +
                L" label=\"" + label_ + L"\"" +
                L" expanded=" + (expanded_ ? L"1" : L"0") +
                L" fixed=" + (fixedMode_ ? L"1" : L"0"));
  return true;
}

// ---- B4k：更新收起态标签（空 = 不显示）----
void FolderWindow::SetLabel(const std::wstring& label) {
  if (label_ == label) return;
  label_ = label;
  Log::Info(std::wstring(L"FolderWindow: 标签 → \"") + label_ + L"\"");
  RelayoutAndRedraw();   // 标签影响收起态包围盒（高度）与渲染内容
}

FolderWindow::FolderWindow()
    : storage_(std::make_unique<b5::ItemStorage>()),
      undo_(std::make_unique<b5::UndoStack>()),
      backups_(std::make_unique<b5::UndoBackups>()) {}

FolderWindow::~FolderWindow() { Destroy(); }

void FolderWindow::Destroy() {
  FinishDropCopies();  // 直接销毁窗口时也要收齐结果，正常退出时已在最终保存前完成
  // D77b：先停快照线程（join），再走后面的拆解 —— 它只投消息，不持有 this，
  //   但消息目标窗口即将销毁，必须先断掉。
  if (desktopSvc_) {
    desktopSvc_->Stop();
    desktopSvc_.reset();
  }
  backups_->Clear();
  StopProcessPolling();    // B7b-3：先摘轮询定时器（窗口销毁后 KillTimer 仍可用，但没必要留）
  StopBackdropCapture();   // B7a-2：先退订，避免抓帧线程回调摸到已销毁的窗口
  capture_ = nullptr;      // 2026-10-25：析构期不再持有可能先被销毁的 CaptureService
  // B7b-3b/3c：气泡窗口必须在**本窗口**之前销毁？—— 不必须（它不持有 this），
  //   但它引用了 renderer_ 的工厂 ⇒ 必须在 renderer_.Shutdown() 之前彻底 Destroy。
  //   BubbleWindow 的析构会 DestroyWindow + ReleaseUlw，顺序在这里显式写清。
  CancelNameTip();
  if (bubble_) {
    bubble_->Destroy();
    bubble_.reset();
  }

  if (hwnd_) {
    // ---- B7c 热点③：GDI 资源必须在窗口**销毁之前**释放 ----
    //   原因：`GetDC(hwnd_)` 拿到的 DC 绑定该窗口，窗口销毁后再 ReleaseDC 属未定义
    //   （实测教训同族：KI-055 的"资源生命周期与句柄顺序"）。故顺序固定为
    //   先放 GDI 资源 → 再 DestroyWindow → 再 Shutdown 渲染器。
    ReleaseSubmitResources();
    // G4：GPU 玻璃资源（窗口销毁即释放；BGRA 字节序纹理不跨窗口复用）
    if (gpuBgTex_) { gpuBgTex_->Release(); gpuBgTex_ = nullptr; }
    if (gpuBgSrv_) { gpuBgSrv_->Release(); gpuBgSrv_ = nullptr; }
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  renderer_.Shutdown();
}

void FolderWindow::SetGrid(GridSpec g, bool animate) {
  if (IsValidGrid(g)) {
    // 合法自定义或预设网格（cols ∈ [2,8], rows ∈ [1,6]）
  } else {
    Log::Warn(L"FolderWindow: 不支持的网格 " + std::to_wstring(g.cols) + L"x" +
              std::to_wstring(g.rows) + L"，回落到 3x3");
    g = GridSpec{3, 3};
  }
  if (g.cols == grid_.cols && g.rows == grid_.rows) return;

  const bool shouldAnim = animate && hwnd_ && expanded_ && anim_.animationsEnabled() &&
                          !(anim_.running() &&
                            (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse));
  if (shouldAnim) {
    RECT prevRect = layout_.panel;
    if (anim_.running() && anim_.kind() == AnimKind::Resize) {
      prevRect = GrowRect(anim_.progress(), resizeFromRect_, resizeToRect_);
    } else if (prevRect.right <= prevRect.left || prevRect.bottom <= prevRect.top) {
      prevRect = layout_.widget;
    }
    grid_ = g;
    currentPage_ = 0;
    hoverIndex_ = -1;
    pressIndex_ = -1;
    HideBubbles();
    ClearPendingLaunch();
    resizeFromRect_ = prevRect;
    resizeToRect_ = prevRect;
    anim_.Start(AnimKind::Resize);
    // RelayoutAndRedraw 会在算完新 layout_ 后写入 resizeToRect_（若面板未变则自动 Stop 动画）
    RelayoutAndRedraw();
    if (anim_.running() && anim_.kind() == AnimKind::Resize) {
      anim_.SetVisualRangePx(TravelPx());
      const RECT canvas = AnimCanvas();
      if (canvas.right > canvas.left && canvas.bottom > canvas.top) {
        StopBackdropCapture();
        StartBackdropCapture(canvas);
      }
      ResetFrameStats();
      ResetFrameIntervalStats();
      if (!PostMessageW(hwnd_, kAnimKickMsg, 0, 0)) {
        Log::Warn(L"FolderWindow: Resize 点火消息投递失败，退回定时器节拍");
      }
      SetTimer(hwnd_, kAnimTimerId, kAnimTimerMs, nullptr);
      Log::Info(L"FolderWindow: 网格容量 → " + FormatGridText(grid_) + L"（平滑过渡动画）");
      return;
    }
    return;
  }

  if (anim_.running() && anim_.kind() == AnimKind::Resize) {
    anim_.Stop();
    if (hwnd_) KillTimer(hwnd_, kAnimTimerId);
  }
  grid_ = g;
  currentPage_ = 0;
  // 网格变了 ⇒ 面板尺寸/分页/格子全变，必须重排（与 SetItems 同理）
  RelayoutAndRedraw();
}

// 按「拖动中 或 激活兜底」收敛鼠标捕获 —— **唯一**的 SetCapture 实现。
// 为什么必须集中：SetCapture 是**每线程唯一**的系统资源，两处各写一份会互相踩
//   （实测首版就是这么坏掉的）：
void FolderWindow::SyncCapture() {
  if (!hwnd_) return;
  const bool want = drag_.active || idrag_.active || (captureFallback_ && !contextMenuOpen_);
  if (want && !captureHeld_) {
    SetCapture(hwnd_);
    captureHeld_ = true;
  } else if (!want && captureHeld_) {
    selfReleasing_ = true;   // 标记"主动释放"，避免被 WM_CAPTURECHANGED 误判成"被外力夺走"
    ReleaseCapture();
    selfReleasing_ = false;
    captureHeld_ = false;
  }
}

// 展开时准备交互：**真正激活**窗口（这是键盘与"点别处收起"共同的前提）。
// 根因见头文件注释；此处只讲实现选择：
//   · SetForegroundWindow 在"当前前台进程是我们"或"用户刚点过我们"时才被允许；
//     系统拒绝时返回 FALSE（不抛异常），此时**退化为 SetCapture 兜底**——
//     捕获期间点窗外会送来 WM_CAPTURECHANGED，我们据此收起，
//     这条路径**不依赖激活状态**，因此对后台进程也成立。
void FolderWindow::PrepareForInteraction() {
  if (!hwnd_) return;
  SetForegroundWindow(hwnd_);
  SetFocus(hwnd_);
  const bool active = (GetForegroundWindow() == hwnd_) || (GetActiveWindow() == hwnd_);
  // ---- 2026-10-15 P0 修复：展开态**始终**持有鼠标捕获 ----
  // 为什么不再"仅在激活失败时才兜底"：
  //   修复前逻辑是 `captureFallback_ = !active` —— 激活**看似成功**时就不设捕获；
  //   但如 WM_ACTIVATE 分支所述，这个"成功"会被系统回滚（我们并非由真实用户输入取得前台）。
  //   于是既没有可靠的激活、又没持有捕获 ⇒ "点窗外收起"失去唯一可靠信号，
  //   只能退回去依赖 WA_INACTIVE —— 那正是误收起的原因。
  //   ⇒ 展开态**无条件**持有捕获：WM_CAPTURECHANGED 由真实的下一击产生，
  //     与激活状态无关，是"面板外点击"唯一可靠的判据。
  //   捕获在收起时由 ReleaseInteraction() 释放（拖动也共用同一收敛点 SyncCapture）。
  captureFallback_ = true;
  SyncCapture();
  // ⚠ 2026-10-15：必须记录**捕获是否真的拿到**（`SetCapture` 的返回值/`GetCapture()` 才作数）。
  //   背景窗口的 SetCapture 可能不被系统受理；若我们只乐观地置 `captureHeld_=true`，
  //   就会出现"既收不到窗外一击、也收不到 WM_CAPTURECHANGED"⇒ 面板永远收不起来。
  //   这条日志是把该假设变成**实测**的唯一手段（排障时先看它）。
  const bool reallyHeld = (GetCapture() == hwnd_);
  Log::Info(std::wstring(L"FolderWindow: 展开获取交互 → 激活=") + (active ? L"成功" : L"被拒") +
            L"（**无条件持有捕获**以可靠判定「面板外点击」）捕获=" +
            (reallyHeld ? L"已拿到" : L"未拿到(系统未受理)"));
}

void FolderWindow::ReleaseInteraction() {
  captureFallback_ = false;
  SyncCapture();
}

// 测试钩子：把"激活被拒 ⇒ 捕获兜底"这一状态**确定性地**装进来。
// 仅改状态位，随后仍走产品自己的 SyncCapture / WM_CAPTURECHANGED 路径。
#ifdef MF_WITH_PROBES
void FolderWindow::SetCaptureFallbackForTest(bool on) {
  captureFallback_ = on;
  SyncCapture();
}
#endif



void FolderWindow::SetItems(std::vector<Item> items) {
  items_ = std::move(items);
  // 图标解析**一次做完**（SetItems 时），帧内绝不解析：
  //   IShellItemImageFactory 首次调用几十 ms，放帧里就是掉帧；且失败要有日志。
  renderItems_.clear();
  renderItems_.reserve(items_.size());
  for (auto& it : items_) {
    RenderItem r;
    r.name = it.name;
    r.missing = it.missing;
    // B7b-3（F7）：跟踪目标 exe 名（显式给的就用显式的；否则按口径自动判定）
    // 2026-10-28（P1-2）：解析结果**写回 `it.trackExe`**。原先只算一次就丢掉，
    //   于是 `SetRunningSet`（2s 轮询，且每当局域网/进程集合变化就会走一遍）对每个
    //   `.lnk` 条目重新做一次 IShellLink 解析（COM + 文件 IO），全在 UI 线程上。
    //   字段本来就是为"解析一次、复用"准备的（`FolderWindow.h:85`），此前**无人写入**。
    if (it.trackExe.empty()) it.trackExe = ProcessWatcher::TrackableExeName(it.entryPath);
    const std::wstring& track = it.trackExe;
    r.running = ProcessWatcher::IsRunning(track, runningExe_);
    if (iconResolver_) r.iconPng = iconResolver_(it.entryPath);
    if (r.iconPng.empty() && !it.missing) {
      // 取不到图标 ≠ 失效：渲染器会画占位块；"失效"必须由调用方显式给
      Log::Warn(L"FolderWindow: 条目图标取不到（画占位，不标失效）: " + it.entryPath);
    }
    renderItems_.push_back(std::move(r));
  }
  // 条目集变了 ⇒ 空态/页数/格子数都会变，必须重排重绘。
  //   此前不重排：`SetGrid` 改了网格也不刷新，且 0 项 → 9 项这种调用会让窗口
  //   停在按空态算出的尺寸上（探针 Create() 时正是 items_ 为空，实测窗口建成 280×300）。
  RelayoutAndRedraw();
}

void FolderWindow::SetGlassStrength(double s) {
  const double nv = std::clamp(s, 0.0, 1.0);
  if (std::fabs(nv - glassStrength_) < 1e-9) return;
  glassStrength_ = nv;
  // 面板正展开：去抖后按新参数重建位移场（见 kGlassTimerId 注释）。
  //   收起态只改缓存值，下次展开生效（不要为一次滑动去抓整段桌面）。
  if (!expanded_ || !hwnd_) return;
  SetTimer(hwnd_, kGlassTimerId, 250, nullptr);   // 同 id 再次调用会重置，天然去抖
}

void FolderWindow::SetBackdropBlur(double b) {
  const double nv = std::clamp(b, 0.0, 1.0);
  if (std::fabs(nv - backdropBlur_) < 1e-9) return;
  backdropBlur_ = nv;
  // 与 SetGlassStrength 同构：σ 是在**抓帧线程的回调里捕获**的（lambda 按值捕获 gp），
  //   不重订阅就永远是旧半径 —— 所以这里必须重订阅，不能只改成员。
  if (!expanded_ || !hwnd_) return;
  SetTimer(hwnd_, kGlassTimerId, 250, nullptr);
}

// ---- D70（2026-10-23）：拖动跟随 —— 订阅区挪到覆盖当前面板 + 提前量，再主动逼一帧 ----
//   为什么不能只 UpdateRegion：挂件被 WDA 排除（自己移动不产生桌面变化），
//   桌面静止时 duplication 不送帧 ⇒ 必须帧泵（B7a-1 的 4×4 小窗手法）。
//   提前量让连续拖动时不必每条鼠标消息都重请求（覆盖判定按已请求区域 ⇒ 天然节流）；
//   泵出的帧走抓帧线程模糊 → 回 UI 线程重画，玻璃内容随位置连续更新，不再 clamp 出拉丝。
void FolderWindow::FollowBackdrop() {
  // ---- D77b（2026-10-25）：快照路径也有"拖动跟随" ----
  //   没有 token（不走 DDA）时要单独处理：按 DDA 同一口径"按已请求区覆盖判定"来节流，
  //   否则每一条 WM_MOUSEMOVE 都会重抓一次 40ms 的全屏快照。
  //   请求是异步的（不卡 UI），但**内容会晚 ~40ms 到位**，所以给 56 DIP 的提前量。
  if (!backdropToken_) {
    if (!desktopSvc_ || !hwnd_) return;
    RECT panel = layout_.panel;
    if (panel.right <= panel.left || panel.bottom <= panel.top) return;
    InflateRect(&panel, DipToPx(24, dpi_), DipToPx(24, dpi_));
    // ---- KI-229（2026-10-27）：覆盖判定看**已到手**的背板，不看"请求过"的区域 ----
    //   `backdropWantRect_` 只表示"请求发出去了"，它可能还在飞、也可能被 gen 丢弃；
    //   按它判定会把面板误判成"已覆盖"而不再补抓。而且它与预热用的 margin（18 DIP）
    //   不是同一口径 ⇒ 旧写法在拖动时几乎**永远判为不覆盖**，每条 mousemove 都去申请一次
    //   （被 120ms 节流吸收，实际退化成一个心跳）。改看真实覆盖后由"面板走出已覆盖区"
    //   触发补抓，节奏自然（约每 80 DIP 一次），也不会与预热抢节奏。
    bool covered = false;
    {
      std::lock_guard<std::mutex> lk(backdropMu_);
      if (backdropCur_ && backdropRect_.right > backdropRect_.left) {
        covered = backdropRect_.left <= panel.left && backdropRect_.top <= panel.top &&
                  backdropRect_.right >= panel.right && backdropRect_.bottom >= panel.bottom;
      }
    }
    if (covered) return;   // 手里的背板仍覆盖面板（含余量）⇒ 不动
    RECT want = panel;
    InflateRect(&want, DipToPx(56, dpi_), DipToPx(56, dpi_));
    StartBackdropCapture(want, false, true);
    return;
  }
  if (!capture_ || !hwnd_) return;
  RECT panel = layout_.panel;     // 屏幕坐标（layout 全是屏幕坐标）
  if (panel.right <= panel.left || panel.bottom <= panel.top) return;
  const int margin = DipToPx(24, dpi_);
  InflateRect(&panel, margin, margin);
  if (hasBackdropWant_ && panel.left >= backdropWantRect_.left &&
      panel.top >= backdropWantRect_.top && panel.right <= backdropWantRect_.right &&
      panel.bottom <= backdropWantRect_.bottom) {
    return;                       // 已请求区域仍覆盖面板（含提前量）⇒ 不动
  }
  RECT want = panel;
  InflateRect(&want, DipToPx(56, dpi_), DipToPx(56, dpi_));   // 拖动提前量
  capture_->UpdateRegion(backdropToken_, want);
  capture_->RequestPump(want);
  backdropWantRect_ = want;
  hasBackdropWant_ = true;
  Log::Info(L"B7a-2: 拖动跟随 → 订阅区挪到 " + std::to_wstring(want.left) + L"," +
            std::to_wstring(want.top) + L" " + std::to_wstring(want.right - want.left) +
            L"x" + std::to_wstring(want.bottom - want.top) + L"（已帧泵逼一帧）");
}

void FolderWindow::SetGlassOpacity(double v) {
  const double nv = std::clamp(v, 0.0, 1.0);
  if (std::fabs(nv - glassOpacity_) < 1e-9) return;
  glassOpacity_ = nv;
  RelayoutAndRedraw();   // GPU 玻璃下一帧直接用新值（无需重订阅）
}

void FolderWindow::SetVeilStrength(double v) {
  const double nv = std::clamp(v, 0.0, 1.0);
  if (std::fabs(nv - veilStrength_) < 1e-9) return;
  veilStrength_ = nv;
  RelayoutAndRedraw();
}

}  // namespace mf
