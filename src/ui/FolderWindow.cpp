#include "ui/FolderWindow.h"

#include "shell/ProcessWatcher.h"
#include <d3d11.h>   // G4：背板上传/玻璃 RTV
#include "ui/GlassShader.h"
#include "ui/GlassShader.h"   // PlateSpec / ParamsFromLook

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

namespace mf {

bool FolderWindow::sDCompEnabled_ = false;   // G2：DComp 呈现开关（--dcomp）
namespace {

constexpr wchar_t kClassName[] = L"MacFolder.FolderWidget";

// 动画帧定时器（设计 §7.8：只在动画期间存在）
constexpr UINT_PTR kAnimTimerId = 0x4D46;   // 'MF'
// ---- D57（2026-10-21 用户「不限制帧率，只为了让它更丝滑」）：**点火消息** ----
//   旧路径只靠 `SetTimer(1ms)` 点火：首个 `WM_TIMER` 会被量化到系统定时器粒度（本机 15.6ms），
//   这段时间窗口停在 p=0，而**弹簧的时间轴已经在走**（`springLastMs_` 在 Start 里就置好了）
//   ⇒ 首帧直接跳过 15.6ms 的进度。实测换算：
//     · 展开段（500ms）：跳过 3.1% —— 勉强看不见；
//     · **反向接续段**（如 171ms，见 Start 的剩余距离缩放）：跳过 **19%** ——
//       用户报的"中途点一下先跳一下"，此前只归因于 `v0 = 0` 的速度断点，其实一半在这里。
//   新路径：`PostMessage` 自投一条消息，WndProc 处理完当前消息后**立即**进帧循环
//   （实测 Start → 首帧 <1ms）。定时器**保留为兜底**：正常路径下循环在入口就 KillTimer，
//   它永远来不及到期 ⇒ 它不再是节拍源，只是"万一 PostMessage 没送到"的保险。
//   ⚠ 这不是"锁帧"：循环仍是一刷新一帧、由墙钟/弹簧推进（D45 的锁帧早已删除）。
constexpr UINT kAnimKickMsg = WM_APP + 11;   // WM_APP+10 已被"首绘"占用，取 +11
constexpr UINT kBackdropMsg = WM_APP + 12;   // B7a-2：抓帧线程 → UI 线程（背板有新帧）
// 折射强度滑块的**去抖定时器**（B7a-2 C，2026-10-22）：
//   设置面板的滑块每移动一像素就写一次 config；若每次都重订阅抓帧，会连续触发帧泵/材质重建。
//   改为 250ms 合并：最后一次改动落定后才重建位移场。
constexpr UINT_PTR kGlassTimerId = 0x4D48;   // 'MH'
// B7b-3（F7）：运行中指示点的轮询定时器（只展开期间存在；收起即 KillTimer）。
//   2s 是 UI-v8 §11.2 的定稿值：足够「点了启动马上看到点」，又不至于让 EnumProcesses 变成常态功耗。
constexpr UINT_PTR kProcessPollTimerId = 0x4D49;   // 'MI'
// D77e（2026-10-26）：预热**延后一拍**的一次性定时器。
//   为什么：冷启动的第一次全屏 PrintWindow 要 46–84ms，而窗口刚建好就预热会与
//   "用户立刻点开"（探针就是立刻展开）的动画并行 ⇒ 展开帧数 24 → 17~19（实测）。
//   延后 350ms：真实用户点不了这么快，探针也不会再撞上。
constexpr UINT_PTR kPrewarmTimerId = 0x4D4A;   // 'MJ'
constexpr UINT kPrewarmDelayMs = 350;
constexpr UINT kProcessPollMs = 2000;
// ---- B7b-3b/3c（2026-10-28）：气泡的两个一次性定时器 ----
//   id 定义在头文件（与 kNameTipDelayMs 一起）：`--test-widget` 要**投递同一条 WM_TIMER**
//   走真实分支（探针里的悬停是合成的，等真定时器的 600ms 会先被 WM_MOUSELEAVE 清掉 hover）。
// 动画帧定时器的**请求**间隔（ms）。见 SetExpanded 处的长注释：请求 1ms 是为了绕开
//   "16ms 被量化成两个 15.6ms 粒度周期 ⇒ 实际 ~31ms"这个坑；真正的节拍由粒度给出。
constexpr UINT kAnimTimerMs = 1;
// 一次 WM_TIMER 唤醒内**最多占用多少毫秒**（时间预算，不是帧数）。
//
// ---- D54（2026-10-16 用户：「让它每一帧都能平滑过渡」）：**时间预算循环已整体删除** ----
//   `kWakeBudgetMs`（15ms 预算）是 D45 的产物。它解决了"一次唤醒内第二次 Tick 看到 dt≈0
//   而根本不画帧"（D44 按帧数循环的失效），但**没有解决节拍本身**：预算循环每唤醒推 2 帧，
//   然后**回到消息循环等下一个 WM_TIMER** ⇒ 帧间隔由"系统定时器粒度（15.6ms，全系统共享且会漂）"
//   与"2 帧的工作量"共同决定，**与 8.33ms 的刷新栅格无关**。
//   实测（本轮从产品日志取，D53b 版）：收起 35~38 帧 / 平均间隔 9.8~10.4ms / 单帧工作仅 2.0~2.3ms
//   / 等 vsync 5.7~6.4ms / 最大间隔 31.2~36.6ms；本机刷新率实测 **120Hz（8.33ms）**
//   ⇒ 与刷新**系统性差拍**：每 ~5 帧多攒一个刷新周期 ⇒ 每 ~5 帧就有一帧被显示两个周期。
//   D54 改为"自走帧循环"（见 `RunAnimationFrameLoop`）：定时器只负责**把循环点着**，
//   之后每帧末尾的 `DwmFlush()` 就是 vsync 节拍源。**预算这个概念随之消失** ——
//   不该由"我们一次占多久"决定节拍，而该由"上屏了几次"决定。
bool g_classRegistered = false;

// ---- D54：这里**曾经**有 `SampleCompositionRefresh()`（取 `cRefresh` 当"上屏保持帧数"）----
//   ⚠⚠ 它是**假判据**，已删除，留痕以免后人再造一遍：
//     原本的推导看起来无懈可击 —— 帧 i 采样到合成计数 R_i，则"画面 i 被显示几个刷新周期"
//     = R_{i+1} − R_i。但**门禁 0 的反向破坏**（把节拍退回 WM_TIMER）下它**恒为 1、断言全绿**
//     ⇒ 该判据测不出被测缺陷。独立探针查明原因：**`cRefresh` 是按需合成计数，不是 vblank 计数**
//     （桌面静止 300ms 只涨 1；紧循环 DwmFlush×30 = 243ms 也只涨 1）⇒ 它只在"我们提交了新内容"
//     时 +1，与"上一张被显示了多久"无关。
//     证据/复现：`tools/recheck/d54-composition-counter.cpp`（ASCII-only，见其头部说明）
//     + `docs/evidence/D54F-composition-counter-*.log`。
//   现改用**发帧间隔分布**（间隔 > 1.5 个刷新周期 ⇒ 上一张必然被显示了 ≥2 个周期），见探针 EvalPacing。

// ---- D54：DWM 合成刷新周期（ms）的**产品侧唯一实现**在匿名命名空间之外 ----
//   （成员函数定义必须出现在**包围**其类命名空间的命名空间里，`mf::<anon>` 并不包围 `mf`；
//     放进匿名命名空间 MSVC 常能编过，但不合规 —— 不留这种坑。见 Create 之前的定义。）

// 把"图标锚点"夹进工作区 —— **拖动时唯一缺的那条屏幕边界约束**。
// 为什么必须有（用户试用实测）：拖动只改了 lastPos_，而 LayoutEngine 只避让**面板**，
//   从不约束**图标本身** ⇒ 图标可以被拖到屏幕外（日志实证：图标 bottom=1257 而工作区底=1200），
//   于是"拖到底部再展开"看起来像"没有屏幕边界概念"。
// 语义：图标必须**完整可见**才能被再次点到；这是"可再操作性"的底线，不是审美偏好。
POINT ClampAnchorToWorkArea(POINT pos, int iconPx, const RECT& work) {
  POINT out = pos;
  const int wl = (int)work.left, wt = (int)work.top;
  const int wr = (int)work.right, wb = (int)work.bottom;
  // 用显式比较而不是 std::min/max：本文件在 NOMINMAX + windows.h 环境下
  //   `(std::max)(...)` 会抑制重载解析（实测 C2672），不如直接写清楚
  if (wr - wl >= iconPx) {
    out.x = (out.x < wl) ? wl : ((out.x > wr - iconPx) ? (wr - iconPx) : out.x);
  } else {
    out.x = wl;
  }
  if (wb - wt >= iconPx) {
    out.y = (out.y < wt) ? wt : ((out.y > wb - iconPx) ? (wb - iconPx) : out.y);
  } else {
    out.y = wt;
  }
  return out;
}

// ---- B4i 切片 4：吸附的**唯一**落点（顺序在夹取之前，见下）----
// 顺序为什么是「先吸附 → 再夹取」而不是反过来：
//   `SnapAnchorToGrid` 内部已经把结果收窄到"仍能完整可见"的**格点**范围内（LayoutEngine 规则②），
//   所以正常情况下夹取是**恒等**的（吸附结果必合法）。保留夹取作为最后一道防线，
//   用于"步长来自回退常量、而工作区比挂件还小"这类退化情形 —— 那时吸附无法保证可见性。
//   若反过来先夹取再吸附，结果会从"合法但非格点"跳到"格点但可能越界"，两条规则互相打架。
POINT SnapThenClamp(POINT want, int iconPx, const RECT& work) {
  mf::GridStep step{};
  // 查询只读、进程内缓存；失败时 step 已填回退值（fromShell=false）
  mf::QueryDesktopIconSpacing(mf::SystemDpi(), &step);
  const POINT snapped = mf::LayoutEngine::SnapAnchorToGrid(want, iconPx, work, step.cx, step.cy);
  return ClampAnchorToWorkArea(snapped, iconPx, work);
}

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
double FolderWindow::CompositionRefreshPeriodMsForTest() {
  DWM_TIMING_INFO ti{};
  ti.cbSize = sizeof(ti);
  if (FAILED(DwmGetCompositionTimingInfo(nullptr, &ti))) return 0.0;
  LARGE_INTEGER f{};
  QueryPerformanceFrequency(&f);
  if (f.QuadPart <= 0 || ti.qpcRefreshPeriod == 0) return 0.0;
  return (double)ti.qpcRefreshPeriod * 1000.0 / (double)f.QuadPart;
}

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
    const POINT c = SnapThenClamp(want, iconPx0, wk);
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

  ApplyDpiForWindow();

  // B1 复检教训（务必保留）：首绘必须在 Create() 内完成，不能只依赖 WM_APP+10 ——
  //   任何不走消息循环的调用方（探针/测试/--test-*）会拿到"无内容且不可见"的窗口。
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  RelayoutAndRedraw();

  lastPos_.x = x;
  lastPos_.y = y;
  hasLastPos_ = true;

  mf::Log::Info(std::wstring(L"FolderWindow: 已创建 ") + std::to_wstring(px) + L"px @ dpi=" +
                std::to_wstring(dpi_) + L" pos=(" + std::to_wstring(x) + L"," + std::to_wstring(y) +
                L") blockFromRegistry=" + (blockFromRegistry_ ? L"1" : L"0") +
                L" label=\"" + label_ + L"\"" +
                L" expanded=" + (expanded_ ? L"1" : L"0"));
  return true;
}

// ---- B4k：更新收起态标签（空 = 不显示）----
void FolderWindow::SetLabel(const std::wstring& label) {
  if (label_ == label) return;
  label_ = label;
  Log::Info(std::wstring(L"FolderWindow: 标签 → \"") + label_ + L"\"");
  RelayoutAndRedraw();   // 标签影响收起态包围盒（高度）与渲染内容
}

FolderWindow::~FolderWindow() { Destroy(); }

void FolderWindow::Destroy() {
  // D77b：先停快照线程（join），再走后面的拆解 —— 它只投消息，不持有 this，
  //   但消息目标窗口即将销毁，必须先断掉。
  if (desktopSvc_) {
    desktopSvc_->Stop();
    desktopSvc_.reset();
  }
  // 2026-10-25（P1）：先停掉后台复制并 join。worker 只持有 copySink_（不持有 this），
  //   置 alive=false 后它不会再往队列里投结果；join 保证退出时没有线程还在碰静态对象。
  if (copySink_) {
    {
      std::lock_guard<std::mutex> lk(copySink_->mu);
      copySink_->alive = false;
    }
    for (auto& t : copyThreads_) {
      if (t.joinable()) t.join();
    }
    copyThreads_.clear();
    std::lock_guard<std::mutex> lk(copySink_->mu);
    copySink_->done.clear();
  }
  // 2026-10-25（P2）：撤销栈只在内存里，进程退出后备份无法再被撤销使用 ⇒ 清掉，
  //   避免 owned 目录长期堆积隐藏副本。仍在撤销栈里的记录在退出后本来就无效。
  for (const auto& bak : ownedBackups_) {
    if (!bak.empty()) DeleteFileW(bak.c_str());
  }
  ownedBackups_.clear();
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

void FolderWindow::SetGrid(GridSpec g) {
  // 只支持设计 §3 的三档（3×3/4×4/5×4）；非法值回落到默认，不静默接受
  if ((g.cols == 3 && g.rows == 3) || (g.cols == 4 && g.rows == 4) ||
      (g.cols == 5 && g.rows == 4)) {
    grid_ = g;
  } else {
    Log::Warn(L"FolderWindow: 不支持的网格 " + std::to_wstring(g.cols) + L"x" +
              std::to_wstring(g.rows) + L"，回落到 3x3");
    grid_ = GridSpec{3, 3};
  }
  currentPage_ = 0;
  // 网格变了 ⇒ 面板尺寸/分页/格子全变，必须重排（与 SetItems 同理）
  RelayoutAndRedraw();
}

// 按「拖动中 或 激活兜底」收敛鼠标捕获 —— **唯一**的 SetCapture 实现。
// 为什么必须集中：SetCapture 是**每线程唯一**的系统资源，两处各写一份会互相踩
//   （实测首版就是这么坏掉的）：
void FolderWindow::SyncCapture() {
  if (!hwnd_) return;
  const bool want = drag_.active || captureFallback_;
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
void FolderWindow::SetCaptureFallbackForTest(bool on) {
  captureFallback_ = on;
  SyncCapture();
}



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

// ---- B7b-1（2026-10-24）：主题（settings.theme）----
//   `auto` 的判据 = 系统"应用使用浅色主题"（HKCU\...\Themes\Personalize\AppsUseLightTheme）。
//   ⚠ 读的是 **AppsUseLightTheme**（应用/任务栏），不是 SystemUsesLightTheme（任务栏/开始菜单）：
//     挂件属于"应用"，跟错旋钮会在"系统深色 + 应用浅色"的机器上给出反的结果。
//   ⚠ 读不到（缺键/非 Windows 默认布局）⇒ 回落深色档 = 现有产品形态，不猜。
bool SystemPrefersDarkApps() {
  HKEY k = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                    KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) {
    return true;
  }
  DWORD v = 1, sz = sizeof(v), type = 0;
  const LSTATUS st = RegQueryValueExW(k, L"AppsUseLightTheme", nullptr, &type, (LPBYTE)&v, &sz);
  RegCloseKey(k);
  if (st != ERROR_SUCCESS || type != REG_DWORD) return true;
  return v == 0;  // 1 = 应用用浅色 ⇒ 内容要深字
}

// ---- B7b-2（2026-10-24）：悬停 / 按压 ----
//   为什么用**命中表**而不是自己算格子：展开态的格子矩形只有 LayoutEngine 知道，
//   而 `HitTestPart` 已经承担了「动画期只认当前玻璃」「圆角/面板口径」这些既有语义。
//   自己再算一遍 = 两处必然分叉（KI-102 同族）。
void FolderWindow::UpdateHover(POINT clientPt) {
  if (!hwnd_ || !expanded_ || drag_.active || idrag_.active) {
    // B7b-3b：收起 / 拖动中不该留一个"待弹"的名称提示（否则它会在别的时候弹出来）
    if (tipCell_ >= 0) CancelNameTip();
    return;
  }
  POINT p = clientPt;
  ClientToScreen(hwnd_, &p);
  int idx = -1;
  const HitPart part = HitTestPart(p, &idx);
  const int want = (part == HitPart::Cell) ? idx : -1;
  if (want == hoverIndex_) return;
  hoverIndex_ = want;
  if (!trackingLeave_) {
    // 只在"进入"时注册一次 TME_LEAVE：否则每帧一条，WM_MOUSELEAVE 会刷爆消息队列
    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
    if (TrackMouseEvent(&tme)) trackingLeave_ = true;
  }
  // ---- B7b-3b（2026-10-28）：名称提示随悬停走 ----
  //   已经弹出来的那一张先撤掉（换格了，位置/内容都变了）；反馈 toast 不归这里管。
  if (!toastActive_ && bubble_ && bubble_->visible()) bubble_->Hide();
  // 再判"新格子的名字是否需要提示"（未截断的格子根本不起定时器）
  if (want >= 0) {
    ArmNameTip(want);
  } else {
    CancelNameTip();
  }
  RelayoutAndRedraw();   // ULW 只有"重画"才会把高光送上去（没有局部失效机制）
}

void FolderWindow::ClearHoverAndPress() {
  if (hoverIndex_ < 0 && pressIndex_ < 0) return;
  hoverIndex_ = -1;
  pressIndex_ = -1;
  // B7b-3b：鼠标离开面板 ⇒ 撤掉名称提示（已弹出的那张也一起收）
  CancelNameTip();
  if (!toastActive_ && bubble_ && bubble_->visible()) bubble_->Hide();
  RelayoutAndRedraw();
}

// ===========================================================================
// B7b-3b（2026-10-28）：名称 tooltip 的**策略**（纯函数，供门禁断言）
// ===========================================================================
// 为什么这也要抽纯函数：产品的判定分散在"悬停 / 定时器 / 动画状态"三处，
//   而探针没法可靠地在真实 600ms 悬停上断言（要么引入不确定等待，要么注入光标 ——
//   后者违反"不注入真实输入"的既有纪律）。把**判定**抽出来，探针就能确定性覆盖四种组合。
bool FolderWindow::ShouldShowNameTip(bool expanded, bool animating, bool truncated) {
  // 三条同时成立才弹：
  //   ① 展开态（收起态没有"条目名"这个概念，只有块下标签 —— 那个标签本来就完整）；
  //   ② 没在动画（形变期几何每帧在变，气泡会追着格子跑；而且此时用户根本没停下来看）；
  //   ③ 名字真的被截断（不截断还弹一条一模一样的提示 = 噪声）。
  return expanded && !animating && truncated;
}

std::wstring FolderWindow::DisplayNameForIndex(int idx) const {
  if (idx < 0) return std::wstring();
  if ((size_t)idx < model_.size()) {
    const b5::Item& it = model_[(size_t)idx];
    return it.display.empty() ? b5::DisplayNameFor(it) : it.display;
  }
  // B4 的 SetItems 路径（探针与"没有 B5 模型"的窗口）
  if ((size_t)idx < items_.size()) return items_[(size_t)idx].name;
  return std::wstring();
}

bool FolderWindow::CellRectScreen(int cell, RECT* out) const {
  if (!out || !expanded_ || cell < 0 || cell >= layout_.itemsOnPage || cell >= layout_.cellCount) {
    return false;
  }
  *out = layout_.cells[cell];
  return (out->right > out->left && out->bottom > out->top);
}

void FolderWindow::ArmNameTip(int cell) {
  CancelNameTip();
  if (!hwnd_ || cell < 0) return;
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return;
  RECT cellRect{};
  if (!CellRectScreen(cell, &cellRect)) return;
  const std::wstring name = DisplayNameForIndex(idx);
  if (name.empty()) return;
  const bool truncated = renderer_.NameTruncatedInCell(
      name, (int)(cellRect.right - cellRect.left), (int)(cellRect.bottom - cellRect.top), dpi_);
  if (!ShouldShowNameTip(expanded_, anim_.running(), truncated)) return;
  tipCell_ = cell;
  SetTimer(hwnd_, kNameTipTimerId, kNameTipDelayMs, nullptr);
}

void FolderWindow::FireNameTip() {
  if (hwnd_) KillTimer(hwnd_, kNameTipTimerId);
  const int cell = tipCell_;
  if (cell < 0) return;
  // 到点后再确认一次"世界没变"：用户可能在这 600ms 里移开/收起/开始拖/翻页。
  if (!expanded_ || anim_.running() || hoverIndex_ != cell || drag_.active || idrag_.active) {
    CancelNameTip();
    return;
  }
  const int idx = CellToItemIndex(cell);
  const std::wstring name = DisplayNameForIndex(idx);
  RECT cellRect{};
  if (name.empty() || !CellRectScreen(cell, &cellRect)) {
    CancelNameTip();
    return;
  }
  const POINT mid{(cellRect.left + cellRect.right) / 2, (cellRect.top + cellRect.bottom) / 2};
  const RECT work = mf::WorkAreaForPoint(mid);
  // 文本上限 = 工作区宽的 55%：再长就截断（气泡里带省略号，但比面板里能多看到 1~2 个字），
  //   超过这个宽度的名字基本都是完整路径被当成名字了。
  const int maxTextW = (int)((double)(work.right - work.left) * 0.55);
  tipCell_ = -1;
  // 决策层证据（探针读；窗口不可见时**只**记这个，不真的弹 —— 否则测试期间会满屏弹窗）
  tooltipText_ = name;
  ++tipFireCount_;
  Log::Info(L"B7b-3b: 名称提示 → " + name);
  if (!IsWindowVisible(hwnd_)) return;
  if (!bubble_) bubble_ = std::make_unique<BubbleWindow>();
  // 悬停提示**不抢反馈的位**：若刚刚弹过一条 toast（1.2~2.4s），这段时间里不弹 tooltip。
  if (toastActive_) return;
  bubble_->Show(renderer_, name, cellRect, work, dpi_, maxTextW, contentDark_);
}

void FolderWindow::CancelNameTip() {
  if (hwnd_) KillTimer(hwnd_, kNameTipTimerId);
  tipCell_ = -1;
}

void FolderWindow::HideBubbles() {
  CancelNameTip();
  if (hwnd_) KillTimer(hwnd_, kBubbleHideTimerId);
  toastActive_ = false;
  if (bubble_) bubble_->Hide();
}

void FolderWindow::ShowFeedback(const std::wstring& text, const RECT& anchorScreen, UINT holdMs) {
  if (text.empty() || !hwnd_) return;
  // 反馈**抢占**气泡：名称提示在这段时间里没有意义（用户刚点了某个格子，注意力在那里）
  CancelNameTip();
  feedbackText_ = text;   // 决策层证据（覆盖式：只有最后一条有意义）
  toastActive_ = true;
  KillTimer(hwnd_, kBubbleHideTimerId);
  SetTimer(hwnd_, kBubbleHideTimerId, holdMs, nullptr);
  Log::Info(L"B7b-3c: 反馈 → " + text);
  if (!IsWindowVisible(hwnd_)) return;   // 无头路径（探针）：只记决策
  if (!bubble_) bubble_ = std::make_unique<BubbleWindow>();
  const POINT mid{(anchorScreen.left + anchorScreen.right) / 2,
                  (anchorScreen.top + anchorScreen.bottom) / 2};
  const RECT work = mf::WorkAreaForPoint(mid);
  const int maxTextW = (int)((double)(work.right - work.left) * 0.55);
  bubble_->Show(renderer_, text, anchorScreen, work, dpi_, maxTextW, contentDark_);
}

// ---- B7b-3（F7 / D19）：运行中指示点 ----
//   口径在 ProcessWatcher；这里只管"刷新时机"与"把结果落到渲染输入"。
void FolderWindow::SetRunningSet(std::set<std::wstring> runningExeNames) {
  if (runningExeNames == runningExe_) return;   // 没变化 ⇒ 不重绘（每 2s 一次，别白烧 GPU）
  runningExe_ = std::move(runningExeNames);
  bool changed = false;
  for (size_t i = 0; i < renderItems_.size() && i < items_.size(); ++i) {
    const std::wstring& path = items_[i].entryPath;
    const std::wstring track =
        items_[i].trackExe.empty() ? ProcessWatcher::TrackableExeName(path) : items_[i].trackExe;
    const bool run = ProcessWatcher::IsRunning(track, runningExe_);
    if (renderItems_[i].running != run) {
      renderItems_[i].running = run;
      changed = true;
    }
  }
  if (changed) RelayoutAndRedraw();
}

int FolderWindow::RefreshRunningNow() { return (SetRunningSet(ProcessWatcher::Snapshot()), runningCountForTest()); }

// ---- 2026-10-28（KI-231①）：生长动画期"点击排队"的策略（纯函数，见头文件）----
bool FolderWindow::ShouldQueueClickDuringGrow(bool expanded, bool running, AnimKind kind,
                                              double progress) {
  if (!expanded || !running) return false;
  if (kind != AnimKind::Expand) return false;   // 收起/翻页期不排队
  return progress >= 0.55;                      // 与 NameAlphaFor 的起亮位置对齐
}

int FolderWindow::runningCountForTest() const {
  int n = 0;
  for (const auto& r : renderItems_) {
    if (r.running) ++n;
  }
  return n;
}

void FolderWindow::StartProcessPolling() {
  if (!hwnd_ || processPolling_) return;
  processPolling_ = true;
  RefreshRunningNow();                                  // 展开那一刻先枚举一次（别等 2s）
  SetTimer(hwnd_, kProcessPollTimerId, kProcessPollMs, nullptr);
}

void FolderWindow::StopProcessPolling() {
  if (!processPolling_) return;
  processPolling_ = false;
  if (hwnd_) KillTimer(hwnd_, kProcessPollTimerId);
  // 收起后指示点不再可见，但状态位留着没意义 ⇒ 清空（下次展开立刻重算）
  if (!runningExe_.empty()) {
    runningExe_.clear();
    for (auto& r : renderItems_) r.running = false;
  }
}

void FolderWindow::SetThemeMode(const std::wstring& mode) {
  // 三档之外的值（含空串）按 auto：与 ConfigStore 的白名单口径一致（那边已把非法值回落成 auto）
  bool dark;
  if (mode == L"dark") dark = true;
  else if (mode == L"light") dark = false;
  else dark = SystemPrefersDarkApps();
  if (dark == contentDark_) return;
  contentDark_ = dark;
  // 纯内容色 ⇒ 不重订阅抓帧、不重建玻璃贴图，重排一次让静止态立即换色即可。
  RelayoutAndRedraw();
}

void FolderWindow::RestartBackdropForGlass() {
  // ⚠ 不再要求 `capture_`（DDA）：D77 之后背板来自宿主快照，DDA 服务只是个空壳。
  //   原来这里因 `!capture_` 直接 return ⇒ 无 DDA 时**模糊/强度滑块整体失效**。
  if (!expanded_ || !hwnd_) return;
  RECT travel = rect();
  travel.left = std::min({travel.left, layout_.widget.left, layout_.panel.left});
  travel.top = std::min({travel.top, layout_.widget.top, layout_.panel.top});
  travel.right = std::max({travel.right, layout_.widget.right, layout_.panel.right});
  travel.bottom = std::max({travel.bottom, layout_.widget.bottom, layout_.panel.bottom});
  StopBackdropCapture();
  // force=true：σ 变了，旧背板是按旧半径烘焙的，必须重裁（走全屏原图缓存，约 2ms）
  StartBackdropCapture(travel, false, true);
  Log::Info(L"B7a-2: 折射强度 → " + std::to_wstring(glassStrength_) + L" / 背景模糊 → " +
            std::to_wstring(backdropBlur_) + L"（已重订阅背板）");
}

void FolderWindow::MaybePrewarmBackdrop() {
  // 首次展开"先灰后跳"的根因：抓帧首帧要等帧泵 + 材质（实测 ~120ms），而展开动画立刻开始。
  //   收起态先预热一次（订阅 → 首帧 → 立即退订），展开时直接复用；不常驻抓帧。
  // ⚠ 不要求 `capture_`：D77 之后背板来自宿主快照，没有 DDA 服务也要能预热。
  if (!hwnd_ || expanded_ || anim_.running()) return;
  // ---- KI-229（2026-10-27，用户上报「拖动小窗时玻璃背景闪动」）：拖动中**不碰背板** ----
  //   本函数只该回答一件事：「收起态静止时，要不要提前备一张 321×321 的底图」。
  //   但它挂在 `RelayoutAndRedraw()` 末尾（每次重排都调），而拖动时面板几何**每帧都在变**
  //   ⇒ 下面的 `geomChanged` 恒真 ⇒ 旧版每帧 `backdropCur_.reset()`；
  //   而 `StartBackdropCapture` 有 120ms 节流（见该函数 `lastShotRequestMs_` 注释），
  //   绝大多数帧的补抓请求被吞掉 ⇒ 一个 120ms 窗口里「~14 帧没有背板 + 1 帧有」。
  //   `GlassShader` 的 alpha 又按 `hasBg` 二选一（glassOpacity ↔ tint.baseAlpha），
  //   于是上屏变成 ~8Hz 的整块明暗/内容跳变 —— 这就是用户看到的"闪动"。
  //   ⇒ 拖动期间的背板跟随**只由 FollowBackdrop() 负责**（它有 56 DIP 提前量 + 覆盖判定，
  //     且"到达即替换"、从不把手里那张清空）。这里直接退出，一不做作废、二不发请求。
  if (drag_.active) return;
  // D77e：窗口刚建好就预热 ⇒ 冷抓帧会与"立刻点开"的动画撞车（实测掉 5–7 帧）。
  //   延后一拍再预热；真实用户的点击不会这么快。
  if (createMs_ > 0.0 && anim_.Now() - createMs_ < (double)kPrewarmDelayMs) {
    SetTimer(hwnd_, kPrewarmTimerId, kPrewarmDelayMs, nullptr);
    return;
  }
  const RECT& pn = layout_.panel;
  if (pn.right <= pn.left || pn.bottom <= pn.top) return;
  // 面板几何变了（尺寸/位置/DPI）⇒ 允许再预热一次
  bool geomChanged = false;
  if (prewarmPanelRect_.right > prewarmPanelRect_.left &&
      (prewarmPanelRect_.left != pn.left || prewarmPanelRect_.top != pn.top ||
       prewarmPanelRect_.right != pn.right || prewarmPanelRect_.bottom != pn.bottom)) {
    geomChanged = true;
  }
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    if (backdropCur_ && backdropRect_.right > backdropRect_.left) {
      // ---- KI-229（2026-10-27）：作废判据从「几何变了/中心距 > 40px」改成「完全画不到」----
      //   ⚠ 旧写法：
      //       if (geomChanged || dx*dx + dy*dy > 40*40) backdropCur_.reset();
      //     它的收益只有一个：面板挪远了以后不再拿旧图采样（避免边缘越界 clamp 拉丝）。
      //     代价却是**接下来若干帧一张背板都没有**（补抓还有 120ms 节流），
      //     而玻璃的 alpha/色源完全由「有没有背板」决定 ⇒ 整块跳变 = 闪动。
      //   ⇒ 正确的取舍是「宁可边缘拉丝一帧，也不要整块消失」：
      //     · 背板是**屏幕坐标对齐**的（GlassShader 用 `panelScreen − bd.screenRect` 采样），
      //       位置变了**不会错位**，只会越界 clamp；
      //     · 新图由 FollowBackdrop 以"到达即替换"的方式换上，中间不需要空窗。
      //     只有旧图与当前面板**完全不相交**（换屏 / 被拖到另一块屏）时才真的留不住。
      RECT overlap{};
      if (!IntersectRect(&overlap, &backdropRect_, &pn)) {
        backdropCur_.reset();
        ++backdropDrops_;      // KI-229：观测（探针断言用；正常拖动应当恒为 0）
      }
    }
  }
  if (geomChanged) prewarmTried_ = false;
  if (backdropToken_ || backdropCur_ || prewarmTried_) return;

  RECT travel = rect();
  travel.left = std::min({travel.left, layout_.widget.left, pn.left});
  travel.top = std::min({travel.top, layout_.widget.top, pn.top});
  travel.right = std::max({travel.right, layout_.widget.right, pn.right});
  travel.bottom = std::max({travel.bottom, layout_.widget.bottom, pn.bottom});
  prewarmTried_ = true;
  prewarmPanelRect_ = pn;
  StartBackdropCapture(travel, true);
}

void FolderWindow::StartBackdropCapture(const RECT& travelScreen, bool oneShot, bool force) {
  // ============================================================================
  // D67（2026-10-23，用户裁定「恢复读屏，要可调背景模糊」）——**推翻 D63 的 early-return**。
  //
  // 为什么改回来（用户原话：「iOS 样式的液态玻璃感，要透明，可以自己调节背景模糊度」）：
  //   D63 取消读屏后，玻璃是"半透明纸"+ 边缘镜面环 —— 看得见背后，但背后**是清晰的**，
  //   所以"模糊"这个旋钮根本不存在。而 iOS 的"透明"是「背后先糊/掰弯再填进玻璃体」，
  //   模糊量为 0 时才等于 D63 那个形态。⇒ 要满足"可调"，必须重新读屏，没有第二条路
  //   （Windows 不给分层窗 backdrop-filter；系统 Mica/Acrylic 与 squircle + ULW 不兼容）。
  //
  // 保留 D63 的**全部成果**，不为读屏再交一次学费：
  //   · 只订阅"整段动画行程的外接矩形"、无订阅者即释放 duplication、30fps 上限、
  //     只按包围盒拷、不落盘 —— 见 `CaptureService.h`；
  //   · HDR scrgb→sRGB OETF 已在 B7a-1 修好（`CaptureReadPixel` 有 4 条纯函数断言守着）；
  //   · 静态桌面必须帧泵（挂件被 WDA 排除，自己移动不产生新帧）；
  //   · 参数只在这里定：模糊半径来自 `theme::FrostForBlur`（**唯一换算点**）。
  //
  // D71（2026-10-23，用户裁定「只保留玻璃的透明感」）——**再次停用读屏**，恢复 D63 形态。
  //   理由（用户原话：「背景依旧有问题，为什么要加背景这个东西」）：模糊 = 必须读屏，
  //   而读屏带来整条问题链（陈旧背板/拖动跟随/帧泵/WDA 排除/不透明体）。用户最终取舍：
  //   透明感（alpha 直接透）> 模糊感（读屏烘焙）。玻璃的透镜带/镜面环/内阴影都不需要背板，
  //   全部保留；`hasBg=false` 路径走 tint.baseAlpha（≈0.42）的透明玻璃。
  //   ⚠ 恢复方法 = 删掉下面这个 return（整条链路原样保留：Legacy / FollowBackdrop /
  //     SetBackdropBlur / FrostForBlur / RequestPump，D67→D70 的学费没有白交）。
  // ============================================================================
  // D74（2026-10-25，用户明确要求）：**产品必须在任何截图/录屏下可见**。
  //   可见性与读屏背板在同一个窗口上互斥：
  //     · 要读到"面板背后的真实桌面"，就必须把自己从桌面复制里排除（WDA）；
  //     · 一旦排除，用户的截图/录屏/远程桌面里这个窗口就消失了（D63/D67 都踩过）。
  //   用户选择可见性 ⇒ 产品**不再读屏**：抓帧服务仍保留给探针/未来，但产品侧不订阅。
  //   DComp 模式也走这条短路，玻璃退回 `hasBg=false` 的透明/边光路径（D71 形态）。
  //   ⚠ 恢复读屏 = 先解决"窗口不依赖 WDA 也能拿到背后背景"（本机没有可行 API），
  //     否则就是拿可见性换模糊，不能只删这个 return。
  // ============================================================================
  // ---- D77 / D77b（2026-10-25）：桌面宿主快照背板（**异步**）----
  //   抓 `Progman`（或壁纸 WorkerW）的快照 —— 它只画「壁纸 + 图标」，**不含本窗口**，
  //   因此不需要 WDA_EXCLUDEFROMCAPTURE，D74 的"截图必须可见"依然成立。
  //   ⚠ 抓一次 = PrintWindow(全屏) + 9MB 拷贝 + 裁剪模糊 = **40–55ms**。
  //     同步放在展开路径里会把「展开时长 ≈500ms」打成 **358ms**（下界 375 ⇒ 红）、
  //     帧数 24→20（实测 A/B）。所以这里**只投请求**，抓帧在工作线程里做，
  //     完成后投 kBackdropMsg，UI 线程 Take() 再重画。
  {
    RECT want = travelScreen;
    const int margin = DipToPx(18, dpi_);   // 与 DDA 路径同一口径：位移一律向内采样
    want.left -= margin;
    want.top -= margin;
    want.right += margin;
    want.bottom += margin;

    // 已有背板**完全覆盖**请求区 ⇒ 复用（覆盖判定，不是中心距：
    //   中心距判据会让"预热的小图"被展开态复用 ⇒ 面板右下角越界 clamp 拉丝）。
    if (!force) {
      std::lock_guard<std::mutex> lk(backdropMu_);
      if (backdropCur_ && backdropRect_.right > backdropRect_.left &&
          backdropRect_.left <= want.left && backdropRect_.top <= want.top &&
          backdropRect_.right >= want.right && backdropRect_.bottom >= want.bottom) {
        return;
      }
    }
    if (!desktopSvc_) return;                       // 线程起不来 ⇒ 保底形态
    if (desktopSvc_->pending()) return;             // 上一张还没回来，不排队
    // ---- 节流（**force 也不绕**）----
    //   拖动时 WM_MOUSEMOVE 很密；缓存命中的裁剪虽然只有 2ms，但每条消息都请求会
    //   把日志写穿（实测一次拖动刷几百行）。120ms ≈ 8 次/秒，肉眼足够连续。
    const double nowMs = anim_.Now();
    if (nowMs - lastShotRequestMs_ < 120.0) return;
    lastShotRequestMs_ = nowMs;
    // ---- 动画期间**不请求**（2026-10-26 复测后定稿）----
    //   即使命中缓存（裁剪 2–3ms）也不划算：结果会投一条 kBackdropMsg，让 UI 线程在
    //   动画中多出一次整幅重绘 + 玻璃贴图失效重算 ⇒ 实测帧数 24 → 17~19。
    //   展开用的是预热那张（覆盖整个行程），位置变了由**落定后**的 RefreshBackdropWhenIdle 补。
    if (anim_.running()) return;

    // σ / 饱和度都来自**唯一换算点**（与 DDA 路径同一个函数，改滑块两边一起动）
    const theme::Frost frost = theme::FrostForBlur((float)backdropBlur_);
    desktopSvc_->Request(want, frost.blurSigmaDip, frost.saturate, dpi_);
    // 请求区记账（拖动跟随的"已请求区"覆盖判定用）
    backdropWantRect_ = want;
    hasBackdropWant_ = true;
    Log::Info(L"D77b: 请求宿主快照 " + std::to_wstring(want.right - want.left) + L"x" +
              std::to_wstring(want.bottom - want.top) + L" σ=" +
              std::to_wstring(frost.blurSigmaDip) + L"DIP" + (oneShot ? L"（预热）" : L""));
  }

  (void)travelScreen;
  (void)oneShot;
  return;
}

void FolderWindow::StartBackdropCaptureLegacy(const RECT& travelScreen, bool oneShot) {
  // D63 的"取消读屏"短路已按 D67 移除；下面的 body 是 B7a-2 的实现，原样复用。
  if (!capture_ || backdropToken_ || !hwnd_) return;
  prewarmOnly_ = oneShot;
  RECT r = travelScreen;
  const int margin = DipToPx(18, dpi_);   // bezel 14 + 余量（位移一律向内采样，不需要更大）
  r.left -= margin;
  r.top -= margin;
  r.right += margin;
  r.bottom += margin;
  GlassParams gp = GlassParamsForStrength(glassStrength_);
  gp.dpi = dpi_;
  // iOS 26（2026-10-22）：抓帧线程只负责"中心磨砂"这一层 —— 参数取 Theme，
  //   不再用 Material 的 soft 预设（0.32px 几乎等于不模糊，白字在花壁纸上会糊）。
  //   饱和度改由 GlassShader 在折射之后做（顺序：blur → 折射 → saturate），这里置 1 免得做两遍。
  // D67：模糊半径来自**唯一换算点** `theme::FrostForBlur`（0–1 → σ DIP）。
  //   ⚠ 这里曾经写死 `DefaultLook().frost.blurSigmaDip`（= 0.6 DIP）——
  //     那是"几乎没有模糊"，等于 D63 之后玻璃里没有模糊可言。滑块要从这里进。
  gp.blur = theme::FrostForBlur((float)backdropBlur_).blurSigmaDip;
  gp.saturation = 1.0f;
  // ---- C 段（2026-10-22）：折射强度不再"写而不读" ----
  //   映射在 `GlassParamsForStrength`（UI-v8 §5 的唯一换算点，`--test-material` 有数值断言）。

  // ---- 2026-10-22 iOS 26：抓帧线程**只做模糊**，折射交给渲染器侧的 GlassShader ----
  //   为什么把折射从这一层删掉：透镜位移必须按"这块玻璃的精确几何 + 每点法线"算，
  //   而几何（面板矩形/圆角/形变进度）只有渲染器在出图那一刻知道。
  //   在抓帧线程按订阅区域算一遍，等于让几何在两处各算一份（KI-102 同族），
  //   且渲染器再折射一次会让边缘被掰两次（观感：折射带翻倍、发虚）。
  //   ⇒ 这里只留 PrepareBackdrop（blur + saturation），是 GlassShader 的输入。
  // 同一位置再次展开：复用上一帧，避免"面板先是一块灰、~100ms 后背板突然出现"的突变。
  //   ⚠ 位置变了必须作废（KI-212/213）：否则新位置会先画上一处桌面的玻璃。
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    if (backdropCur_ && backdropRect_.right > backdropRect_.left) {
      const int dx = (backdropRect_.left + backdropRect_.right) / 2 - (r.left + r.right) / 2;
      const int dy = (backdropRect_.top + backdropRect_.bottom) / 2 - (r.top + r.bottom) / 2;
      if (dx * dx + dy * dy > 40 * 40) backdropCur_.reset();   // 位置变了 ⇒ 旧背板作废
    }
  }
  std::wstring err;
  backdropToken_ = capture_->Subscribe(
      r,
      [this, gp](const CaptureFrame& f) {
        if (!f.bgra || f.w <= 0 || f.h <= 0 || f.stride < f.w * 4) return;
        // ⚠ 这是**抓帧线程**：只做纯 CPU 计算 + 换缓冲 + 投消息，绝不碰 D2D / 窗口
        std::vector<uint8_t> out;
        if (!PrepareBackdrop(f.bgra, f.w, f.h, f.stride, gp, &out)) return;
        auto buf = std::make_shared<std::vector<uint8_t>>(std::move(out));
        uint64_t seq = 0;
        {
          std::lock_guard<std::mutex> lk(backdropMu_);
          backdropCur_ = std::move(buf);
          backdropRect_ = f.regionPx;
          backdropW_ = f.w;
          backdropH_ = f.h;
          seq = ++backdropSeq_;
        }
        if (seq == 1) {
          Log::Info(L"B7a-2: 首帧背板 " + std::to_wstring(f.w) + L"x" + std::to_wstring(f.h) +
                    L" fmt=" + std::to_wstring((int)f.format) + L"（模糊就绪，折射由 GlassShader 做）");
        }
        if (hwnd_) PostMessageW(hwnd_, kBackdropMsg, 0, 0);
      },
      &err);
  if (!backdropToken_) {
    Log::Warn(L"B7a-2: 背板订阅失败（材质退化为保底）: " + err);
    prewarmOnly_ = false;
    prewarmTried_ = false;
  } else {
    // D74（2026-10-25）：**不再设置 WDA_EXCLUDEFROMCAPTURE**。产品必须始终可被
    //   截图/录屏/远程桌面拍到；抓帧背板已停用（见 StartBackdropCapture 的 D74 短路）。
    backdropWantRect_ = r;          // D70：拖动跟随的覆盖判定基准
    hasBackdropWant_ = true;
    Log::Info(L"B7a-2: 背板订阅 " + std::to_wstring(r.right - r.left) + L"x" +
              std::to_wstring(r.bottom - r.top) + L" σ=" + std::to_wstring(gp.blur) +
              L"DIP blur=" + std::to_wstring(backdropBlur_));
  }
}

void FolderWindow::StopBackdropCapture() {
  if (capture_ && backdropToken_) capture_->Unsubscribe(backdropToken_);
  backdropToken_ = 0;
  hasBackdropWant_ = false;       // D70
  // D74：产品从不设置 WDA，这里不需要恢复（保留注释避免以后又加回来）。
  // ⚠ 刻意**不清** backdropCur_：同位置再次展开可立即复用（消除背板晚到的突变）。
  //   位置变化时由 StartBackdropCapture 的中心距判据作废旧背板。
}

bool FolderWindow::TakeBackdropIfReady() {
  if (!desktopSvc_) return false;
  DesktopBackdropResult r;
  if (!desktopSvc_->Take(&r)) return false;
  auto buf = std::make_shared<std::vector<uint8_t>>(std::move(r.bgra));
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    backdropCur_ = std::move(buf);
    backdropRect_ = r.screenRect;
    backdropW_ = r.w;
    backdropH_ = r.h;
    ++backdropSeq_;
  }
  Log::Info(L"D77b: 背板就绪 " + std::to_wstring(r.w) + L"x" + std::to_wstring(r.h) +
            L" host=" + r.hostKind + L" 耗时=" + std::to_wstring((int)desktopSvc_->lastMs()) +
            L"ms 全屏抓=" + std::to_wstring((int)desktopSvc_->fullCaptures()) + L" 命中缓存=" +
            std::to_wstring((int)desktopSvc_->fullHits()) + L" 丢弃=" +
            std::to_wstring((int)desktopSvc_->dropped()));
  return true;
}

// ---- D77（2026-10-25）：**静止时**补抓背板 ----
//   为什么要有这一步：抓一次宿主快照 40–55ms，绝不能落在动画里（见 StartBackdropCapture 的
//   硬规矩）。而"第一次展开"可能还没预热过（程序刚起、用户立刻点开）⇒ 动画结束后补抓一张，
//   下一帧（kBackdropMsg 触发重绘）玻璃就有背景了。
//   只有一个"覆盖面板就没必要重抓"的判据，避免每次展开都花 40ms。
void FolderWindow::RefreshBackdropWhenIdle() {
  if (anim_.running() || !expanded_) return;
  if (layout_.panel.right <= layout_.panel.left) return;
  // 4s 节流：陈旧刷新的目的是"壁纸/图标变了能自愈"，不需要更密（每次仍是一次全屏 PrintWindow）。
  const double nowMs = anim_.Now();
  if (nowMs - lastRefreshMs_ < 4000.0) return;
  lastRefreshMs_ = nowMs;
  // force=true：不看"已覆盖"，因为这一类就是为了内容变了才重抓
  StartBackdropCapture(layout_.panel, true, true);
}

bool FolderWindow::SetExpanded(bool on) {
  if (expanded_ == on) return false;
  // B7b-2：状态切换先清悬停/按压（收起后条目不存在；展开后鼠标位置也已换坐标系）
  hoverIndex_ = -1;
  pressIndex_ = -1;
  // B7b-3b/3c：状态切换把气泡全收掉 —— 名称提示的锚点是"旧状态的格子"，
  //   反馈 toast 留在收起态也没有可读的上下文（用户已经在看别的了）。
  HideBubbles();
  // 2026-10-28（KI-231①）：收起 ⇒ 丢弃"排队待启动"的点击（否则它会在下一次动画结束时偷偷生效）
  pendingLaunchCell_ = -1;
  pendingLaunchAdmin_ = false;
  const RECT beforeRect = rect();   // B7a-2：展开前窗口（行程包围盒要用）
  expanded_ = on;
  // 状态切换时取消挂起的"折射强度重建"（收起后不应再抓帧）。
  KillTimer(hwnd_, kGlassTimerId);
  // 切片 4：状态切换交给动画推进（设计 §4；**2026-10-15 D30 起：展开 500ms / 收起 360ms**）。
  //   注意**不要在这里 RelayoutAndRedraw()** —— 那会让窗口瞬间跳到终态，动画就看不见了。
  //   首帧由 TickAnimation() 触发；若调用方不走消息循环（探针），它必须自己 Tick。
  // D58：判停要按"视觉行程（px）"，但**行程只能等重排之后才知道**（展开态包围盒是重排算出来的；
  //   Start 必须在前 —— 否则 RelayoutAndRedraw 会按 p=1 画终态、用户看到"先跳一下"）。
  //   ⇒ Start 用标称时长起步，重排完立刻补设行程（首次 Advance 之前，判停还没用过它）。
  // ---- 2026-11-03（KI-289）：**动画开始前**把本页图标解码完 ----
  //   为什么必须在这里（而不是让渲染器在帧里解）：`getIcon` 是同步 WIC 解码，单张 3~20ms；
  //   收起态 3×3 微预览只用得到 9 张，剩下的条目**第一次**被画到就是展开动画的第一帧
  //   ⇒ 那几帧一次性塞进 10~20 次解码 ⇒ 单帧 20~40ms ⇒ 一帧占 2~3 个刷新周期（用户看到"打开一抖"）。
  //   放这里的好处：窗口还停在收起态，用户看到的是块本身；这段耗时被"按下到开始动"吸收掉。
  //   ⚠ 只预热**本页**（`itemsOnPage`）：翻页另有 SetPage 路径，预热整本会是几十张解码。
  //   ⚠ 必须早于 `anim_.Start`：否则第一帧就可能已经先画了（预热就白做）。
  if (on) {
    std::vector<std::wstring> iconPaths;
    iconPaths.reserve((size_t)layout_.itemsOnPage);
    const int pageBase = currentPage_ * (layout_.perPage > 0 ? layout_.perPage : 0);
    for (int i = 0; i < layout_.itemsOnPage; ++i) {
      const int idx = pageBase + i;
      if (idx >= 0 && idx < (int)renderItems_.size()) iconPaths.push_back(renderItems_[(size_t)idx].iconPng);
    }
    const int n = renderer_.PrewarmIcons(iconPaths, (float)dpi_ / 96.0f);
    if (n > 0) {
      Log::Info(L"KI-289: 展开前预热图标 " + std::to_wstring(n) + L" 张（缓存共 " +
                std::to_wstring(renderer_.iconCacheSizeForTest()) + L" 张）");
    }
  }
  anim_.Start(on ? AnimKind::Expand : AnimKind::Collapse);
  if (desktopSvc_) {
    desktopSvc_->SetAnimating(true);                  // D77b：动画期间禁止真抓
    desktopSvc_->SetExpanded(on);                     // D77d：展开态不刷新全屏原图
  }
  // 窗口尺寸先落到目标包围盒（否则没有地方画中间态）
  RelayoutAndRedraw();
  if (on) {
    // B7a-2：按**整个行程**订阅（图标 → 面板）。挂件被 WDA 排除 ⇒ 自己移动不产生新帧，
    //   所以必须一次订够，再在帧里滑动取窗（见 CaptureService.h 文件头）。
    //   ⚠ G4 修复（2026-10-23）：收起态的**预热订阅**（MaybePrewarmBackdrop，区域只有
    //     收起块+边距 ≈236×158）还在 ⇒ StartBackdropCaptureLegacy 见 token 就跳过，
    //     背板永远停在预热区，展开玻璃采样大面积越界 clamp（实拍：玻璃右下透出锐利桌面）。
    //     ⇒ 订阅前先退订，保证区域是行程级。
    RECT travel = beforeRect;
    travel.left = std::min({travel.left, layout_.widget.left, layout_.panel.left});
    travel.top = std::min({travel.top, layout_.widget.top, layout_.panel.top});
    travel.right = std::max({travel.right, layout_.widget.right, layout_.panel.right});
    travel.bottom = std::max({travel.bottom, layout_.widget.bottom, layout_.panel.bottom});
    StopBackdropCapture();
    StartBackdropCapture(travel);
  }
  // D58：重排之后 `layout_` 才是**本次状态**的包围盒 ⇒ 此刻才算得出正确的视觉行程。
  anim_.SetVisualRangePx(TravelPx());
  // 设计 §7.6：展开时按需去掉 NOACTIVATE 以接收键盘；收起即恢复
  LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
  if (on) ex &= ~(LONG_PTR)WS_EX_NOACTIVATE;
  else ex |= (LONG_PTR)WS_EX_NOACTIVATE;
  SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
  // ⚠ 摘掉 NOACTIVATE **只是允许**被激活，它本身**不会**让窗口变成激活态 ——
  //   这正是"展开后点别处不收起 / 键盘完全无效"的根因（2026-10-14 日志实证）。
  //   必须显式激活；激活被系统拒绝时走 SetCapture 兜底（两条路都覆盖"面板外点击"）。
  if (on) PrepareForInteraction();
  else ReleaseInteraction();
  // B7b-3（F7）：展开即开始 2s 轮询运行中状态，收起即停（UI-v8 §11.2「静止停止」）
  if (on) StartProcessPolling();
  else StopProcessPolling();
  // 动画帧定时器：只在动画期间存在（设计 §7.8）。
  // ⚠ 2026-10-15（B7c 帧节拍实验）：请求 **1ms** 而不是 16ms。原因（实测）：
  //   `SetTimer` 的**实际**节拍受系统定时器粒度限制（本机默认 ≈15.6ms），而请求值会被
  //   **量化到粒度的整数倍** —— 请求 16ms ⇒ 实际落到 ~31.2ms（两个粒度周期），
  //   再叠加 TickAnimation 内的 DwmFlush ⇒ 明文实测**平均间隔 26.7–31.5ms、只出 10–11 帧**。
  //   请求 1ms 则每个粒度周期都会到期（≈15.6ms），且 WM_TIMER 是**合并**消息
  //   （队列里已有就不再入队）⇒ 不会灌爆消息队列；单帧工作只有 ~9.4ms < 15.6ms，
  //   于是节拍由"定时器粒度"给出、恰好接近一个刷新周期 ⇒ 帧数向 18（60fps）靠拢。
  //   本改动**不动**系统定时器分辨率（不用 `timeBeginPeriod`），动画结束即 KillTimer。
  ResetFrameStats();
  ResetFrameIntervalStats();
  // ---- D57：**先点火，再挂兜底定时器** ----
  //   顺序有讲究：先 Post 再 SetTimer ⇒ 循环启动时定时器已挂好、又还没到期，
  //   循环入口的 KillTimer 能可靠摘掉它（反之若先 SetTimer 后 Post，结果相同，
  //   但"Post 失败时还有定时器"这个兜底只在 Post 之后才成立，故按此序写）。
  if (!PostMessageW(hwnd_, kAnimKickMsg, 0, 0)) {
    Log::Warn(std::wstring(L"FolderWindow: 点火消息投递失败 err=") +
              std::to_wstring(GetLastError()) + L" —— 退回定时器节拍");
  }
  SetTimer(hwnd_, kAnimTimerId, kAnimTimerMs, nullptr);
  Log::Info(std::wstring(L"FolderWindow: 展开态 → ") + (on ? L"展开" : L"收起") +
            L" 包围盒=" + std::to_wstring(layout_.widget.right - layout_.widget.left) + L"x" +
            std::to_wstring(layout_.widget.bottom - layout_.widget.top));
  return true;
}

bool FolderWindow::SetPage(int page) {
  int p = page;
  if (layout_.pageCount > 0) p = std::clamp(p, 0, layout_.pageCount - 1);
  else p = 0;
  if (p == currentPage_) return false;
  currentPage_ = p;
  focusedCell_ = -1;
  // B7b-2：翻页后格子已经换了一批 ⇒ 悬停/按压索引失效（不清会高亮到同名格号的另一条）
  hoverIndex_ = -1;
  pressIndex_ = -1;
  // B7b-3b：翻页同理 —— 待弹的提示属于"上一页的那一格"，必须撤掉（已弹出的那张也收）
  CancelNameTip();
  if (!toastActive_ && bubble_) bubble_->Hide();
  // ---- 2026-10-21：生长/收缩中翻页，先把生长**落定** ----
  //   否则 `Start(Page)` 改掉 kind 之后，`RelayoutAndRedraw` 不再走 AnimatedWidgetRect，
  //   窗口会被直接设成"当前状态的终态包围盒"（展开→275×275、收起→95×95）——
  //   从中间尺寸一步跳过去，同时生长动画被静默取消（用户上报的"翻页时抽一下"）。
  //   现在语义明确：本次生长立即完成（progress=1），翻页从终态开始。
  if (anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
    anim_.Stop();   // running=false、progress=1；kind 由下面的 Start(Page) 覆盖
  }
  anim_.Start(AnimKind::Page);   // 翻页 220ms（设计 §3 满员行）
  RelayoutAndRedraw();
  ResetFrameStats();             // 同上：每次动画从零统计（B7c 帧诊断）
  ResetFrameIntervalStats();
  // D57：翻页同样走"点火消息"（理由见 SetExpanded 处注释）
  PostMessageW(hwnd_, kAnimKickMsg, 0, 0);
  SetTimer(hwnd_, kAnimTimerId, kAnimTimerMs, nullptr);
  return true;
}

void FolderWindow::OnKeyDown(WPARAM vk) {
  // 设计-v4 §3 键盘行（原 A21，已并入本批自检）：
  //   Esc 收起；1-9 启动**当前页**第 N 项；PageUp/PageDown 或 ←/→ 翻页；Enter 启动聚焦项。
  // ⚠ 不用全局钩子（附录 C 第 1 条）：全靠窗口消息；展开态由 §7.6 允许的
  //   "临时去掉 WS_EX_NOACTIVATE" 拿到键盘焦点（见 SetExpanded）。
  // ---- 2026-10-21：生长/收缩期间**只放行 Esc** ----
  //   ① 条目启动（1-9 / Enter）用的是**终态格位**，而画面还在缩放 ⇒ 用户看到的
  //      与"被启动的那一项"不是同一个东西（与命中测试同一条缺陷的键盘侧）；
  //   ② 翻页会让窗口立刻落定到终态（见 SetPage 的守卫），按一下就是一次跳变。
  //   动画只有 360~500ms，等它结束再响应是更稳的语义。
  if (anim_.running() && (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse) &&
      vk != VK_ESCAPE) {
    return;
  }
  switch (vk) {
    case VK_ESCAPE:
      if (expanded_) {
        Log::Info(L"FolderWindow: Esc → 收起");
        SetExpanded(false);
      }
      return;

    case VK_PRIOR:   // PageUp
    case VK_LEFT:
      Log::Info(L"FolderWindow: 翻到上一页");
      SetPage(currentPage_ - 1);
      return;

    case VK_NEXT:    // PageDown
    case VK_RIGHT:
      Log::Info(L"FolderWindow: 翻到下一页");
      SetPage(currentPage_ + 1);
      return;

    // ---- B5：Ctrl+Z 撤销（F6 / D17）----
    //   ⚠ winuser.h 没有 VK_Z 常量（只有 VK_A..VK_Z 那批里的少数字母并没有全给），
    //   实测直接用 VK_Z 是 C2065 未声明标识符。字母键的码值就是其大写字符本身的 ASCII。
    case 'Z':
      if (GetKeyState(VK_CONTROL) < 0) {
        Log::Info(L"FolderWindow: Ctrl+Z → 撤销");
        Undo();
        return;
      }
      return;

    case VK_RETURN:
      if (expanded_ && focusedCell_ >= 0 && focusedCell_ < layout_.itemsOnPage) {
        // B5：Enter 真正启动（改前只记日志、注释写"真启动归 B5"）
        LaunchCell(focusedCell_, false);
      }
      return;

    default:
      break;
  }

  // 1-9：启动当前页第 N 项（FD-12：4×4/5×4 多页时只对应当前页，跨页靠翻页键）
  if (vk >= '1' && vk <= '9') {
    const int n = (int)(vk - '1');
    if (expanded_ && n < layout_.itemsOnPage) {
      focusedCell_ = n;
      // B5：真正启动（改前只记 lastActivated_、注释写"真启动归 B5"）
      LaunchCell(n, false);
    }
  }
}

// ---- D54：自走帧循环（一刷新一帧；`DwmFlush` 为节拍源）----
// 为什么必须是"自走"，而不是"每次唤醒推几帧"（四代留痕见 WM_TIMER 处与文件头常量段）：
//   只要**回到消息循环去等定时器**，帧间隔就由系统定时器粒度（本机 15.6ms、全系统共享、会漂）
//   决定，与 8.33ms 的刷新栅格必然差拍（实测平均 10ms ⇒ 每 ~5 帧一帧被显示两个周期）。
//   把"等定时器"换成 `DwmFlush()`（= 等下一次合成）之后，发帧与刷新**同相**：每帧恰好一个周期。
//   已实测 DwmFlush 在紧循环里确实按 vsync 阻塞：30 次平均 8.13ms（7.41~9.42ms）
//   —— 证据 docs/evidence/D43-dwmflush-pacing-20261016.log。
// 为什么循环里**泵消息**（而不是干等）：
//   · 不泵 = 整段动画期间窗口不处理任何消息 ⇒ 输入无响应、动画期间无法再点（比抖动更糟）；
//   · 泵了 = 与探针既有的 `pumpUntilIdle`（PeekMessage + DispatchMessage）**同一种结构**，
//     该结构已跑过整轮门禁，不是新机制（避免"产品一套、夹具一套"的分叉）。
// 重入防护（`animFrameLoopActive_`）：循环内派发的 WM_TIMER 会再次进到这里；
//   而"动画期间再点一下图标"会在循环内改动画方向（`Animator::Start` 对**同型**动画只改方向、
//   不重置时钟）—— 外层循环继续按新方向跑完即可，**不需要递归**，这正是想要的语义。
void FolderWindow::RunAnimationFrameLoop() {
  if (animFrameLoopActive_) return;   // 重入：外层循环还在跑，交给它
  if (!hwnd_ || !anim_.running()) {
    // 无事可做（含探针"手动驱动已跑完"的路径）：按契约把表摘掉
    KillTimer(hwnd_, kAnimTimerId);
    return;
  }
  animFrameLoopActive_ = true;
  // ---- D57：**唯一**的"节拍被交出去几次"观测点 ----
  //   放在这里（真正开跑的那一刻）而不是消息处理器里：队列里残留的过期点火消息
  //   （上一段动画留下的）走不到这一行，于是计数恒等于"本段动画被点着几次" —— 正常 1。
  ++timerWakeDrives_;
  // ---- D57：弹簧时钟锚到此刻 ----
  //   `Start()` 之后还有一次 `RelayoutAndRedraw()`（重排 + 整幅渲染），那段时间窗口上仍是
  //   p=0 的画面，弹簧却已经在走 ⇒ 首帧会跳过 8.7ms（展开）/ **18.4ms（收起 = 7.5%、
  //   350px 上 26px）**。锚定后首帧 p≈0，跳变消失（详见 Animator::AnchorClockToNow）。
  anim_.AnchorClockToNow();
  // 进入循环即摘表：节拍不再由定时器给（契约"SetTimer 只在动画期间存在"仍成立 —— 收尾再摘一次）
  KillTimer(hwnd_, kAnimTimerId);

  while (hwnd_ && anim_.running()) {
    const double tIter0 = anim_.Now();
    if (!TickAnimation()) {
      // 本帧无实质变化（末段亚像素级位移）：不重绘，但仍要让出**一个 vsync** ——
      //   否则这一小段时间会退化成忙等（烧 CPU 且没有任何画面变化）。
      if (!dwmFlushDisabled_) DwmFlush();
    }
    const double tIterMid = anim_.Now();
    PumpMessagesDuringAnimation();
    // [B7d 诊断 · 临时] 循环各段耗时：帧内(Tick) / 泵消息(Pump) / 合计迭代
    sumPumpMs_ += (anim_.Now() - tIterMid);
    sumIterMs_ += (anim_.Now() - tIter0);
  }

  animFrameLoopActive_ = false;
  KillTimer(hwnd_, kAnimTimerId);   // 契约：动画结束即摘表（同上，唯一实现见 SyncCapture 之外的注释）
}

// 帧间泵消息（只泵本线程消息；与 main.cpp 的 `GetMessage` 循环同源，但不阻塞）。
void FolderWindow::PumpMessagesDuringAnimation() {
  MSG m{};
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
    if (m.message == WM_QUIT) {
      // ⚠ 不能吞掉退出消息：重新投出去消息队列，并结束本段动画。
      //   吞掉会让"点托盘退出"在动画期间**偶发失效** —— 那种"有时候退不掉"最难查。
      PostQuitMessage((int)m.wParam);
      anim_.Stop();
      return;
    }
    TranslateMessage(&m);
    DispatchMessageW(&m);
    if (!hwnd_) return;   // 消息处理里把窗口销毁了（退出流程）⇒ 立即收手
  }
}

// ---- 2026-10-15：窗口生长几何（用户口径"窗口由小变大"）----
// 为什么放在 FolderWindow 而不是 LayoutEngine：
//   引擎产出的是**契约量**（面板/包围盒，有等式断言与持久化语义）。动画是**表现层**，
//   引入"中间态"会污染契约。这里只做"在两个已知矩形之间插值"，不动引擎一根毫毛。
//
// ⚠⚠ 2026-10-15 口径修正（用户试用后明确）：**不是"固定一个角向对角打开"，而是"缓缓铺开"**。
//   前一版把块的某一个角**钉死**，观感是"从那个角向外掀开/朝一边张开"，用户明确否决。
//   现改为**中心铺开**：尺寸在两端之间插值的同时，**中心也从起点中心平移到终点中心**，
//   于是四条边**都在动**、容器围绕自身缓缓涨开（而不是绕一个固定角旋转式打开）。
//   几何上必须让中心漂移：面板按契约位于块的右下方，若中心钉死在块中心，
//   终态窗口就无法与"锚点∪面板"的包围盒重合（会露不出面板）。
// ⚠⚠ 2026-10-15 口径修正之二（用户上报「内部缩放和外框缩放不同步」）：
//   **外框必须等比缩放**，不能两轴各自插值。
//   根因（实测，见 --test-widget 的"⑦e 形变期内外缩放同步"）：
//     · 旧实现 `w = w0 + (w1−w0)·p`、`h = h0 + (h1−h0)·p` ⇒ 外框**宽高比一路在变**
//       （收起 120×85 = 1.41 → 展开 325×325 = 1.00）；
//     · 而内容（块趟/面板趟）是**等比 contain** 映射到窗口里 ⇒ 内容尺度被窗口的**窄边**卡住，
//       当窗口某一边先长到位、另一边还没长够时，内容就"跟不上"外框。
//     · 实测偏差**全程 17–22%**（内容一致落后外框；p=25% 时最大 22%）。
//   修法：外框按**单一缩放因子**等比插值 ——
//     `s = min(w0/w1, h0/h1) + (1 − min(w0/w1, h0/h1)) · p`，`w = w1·s`、`h = h1·s`。
//     ⇒ 外框在整段动画里与终态**保持同一宽高比**，于是 contain 恰好铺满窗口（不再被某一轴卡住），
//       **内容与外框同步增长**（同一 s）。p=1 精确给 `to`。
//
// ⚠⚠ 2026-10-16 用户上报（D38）：「过渡动画不完整，收缩时会到一个大小后立刻变成一格大小，
//    中间无过程」。**实测复现**：展开 275x275 → #56(86x86) → 直接变 120x85。
//    **根因（数学冲突）**：等比插值 `w = w1·s, h = h1·s` 在 `w1 == h1` 时恒有 `w == h`，
//      ⇒ 只能到达**同宽高比**的端点；而当时两端是「收起 120x85（非方）↔ 展开 275x275（方）」
//      ⇒ `p=0` 只给到 85x85、**到不了** 120x85 ⇒ 末段停住 + 硬跳 34px。
//    **修法（用户选定「B」：把收起态做成正方形）** —— 这是**数学根治**，不是补丁：
//      两端同比 ⇒ 等比插值自动闭合 ⇒ **端点逐值保真**，无需任何"末端补形变"。
//      （登记一次走过的弯路：我先按"等比 + 末端补形变（kTailP=0.85）"做了补丁，
//        能修端点但会引入末段宽高比 138% 的形变；用户提出"收起态做成正方形"才是正解，
//        补丁已撤除，只留下本段注释作为记录。）
//    ⚠ 与之配套的断言（D34/D38 当时**都没有**这类断言）：`GrowRect(0) == from`、
//      `GrowRect(1) == to`（逐值）—— 见 --test-widget 的「D38 端点保真」一组。
// ---- D65（2026-10-22）：`EndpointScale` / 唯一等比因子 **已删除** ----
//   D39 的修法是"把收起态做成正方形让两端同比"—— 那对 3×3 成立，但**面板不保证是正方形**
//   （空态 190×109、非方形 445×360），于是 `s0 = min(...)` 在 p→0⁺ 与 from 不闭合
//   （KI-169 登记、审计 P1-1 实测 40px 跳变）。逐轴插值后"等比因子"不复存在，
//   函数一并删除 —— 留着等于给"重新引入等比"开口子。

// ---- D59（2026-10-21）：**精确（浮点）生长矩形** = 唯一几何真源 ----
//   为什么要拆成"浮点算法 + 整数取整"两层（known-issues §57.3「末段整数台阶」）：
//     · 窗口矩形只能是整数（Win32 约束）⇒ 动画后段每帧变化 <1px 时，屏幕上是"隔 1~3 帧跳 1px"；
//     · 而**内容**不必受这个约束：D2D 可以把 189.4px 的面板如实画出来（边缘抗锯齿）。
//   ⇒ 本函数给出**精确小数**矩形（GrowRect = 它的整数外壳，只负责窗口）；渲染器按它画内容。
//   ⚠ 两条式子必须**同源**（KI-102 家族教训）：谁也别再另写一份插值。
//   ⚠ 取整口径 = **向外**（left/top 向下、right/bottom 向上）：
//     这样"内容永远完整落在这张位图里"，任何一帧都不会被窗口边界切掉 0.4px 的抗锯齿边；
//     代价是窗口最多比内容大 1px（整幅透明区不参与合成 ⇒ 观感无代价）。
//     端点仍**逐值**返回 `from` / `to`（它们是整数）⇒ D38/D43 的端点保真不受影响。
// ---- D65（2026-10-22）：**逐轴插值**（"一个窗口"口径）----
//   用户口径（本轮原话）：「缩放动画本质只是一个窗口的放大缩小，并不是两个窗口，所以所有的改动
//   应该是同步的」。诊断见设计笔记：同一个 p 曾同时驱动三条互不相同的几何链
//   （窗口=等比 s、玻璃容器=逐轴 lerp、内容=contain 等比），三者在同一帧给出三个不同矩形
//   ⇒ 屏幕上就是"外框已到位、玻璃还在收敛、内容又是另一个比例"。
//
//   ⚠ 为什么必须放弃"单一等比因子"（原 `s0 + (1−s0)p`，w/h 共用一个 s）：
//     端点宽高比不同时（收起 95×95 vs 空态 190×109 / 非方形 445×360），
//     **"等比缩放"与"端点精确闭合"在数学上不可兼得**。旧式取 `s0 = min(...)` 保等比，
//     代价是 p→0+ 的矩形不等于 from：
//       空态  s0 = min(95/190, 95/109) = 0.5 ⇒ GrowRectF(0⁺) = 95×54.5，而 GrowRectF(0) = 95×95
//       ⇒ **首帧高度跳 40px**（审计 P1-1 实测 97×55 vs 95×95）；5×4 跳 16~17px；3×3 因面板恰好
//       正方形而不暴露（历史门禁夹具只有 3×3，所以长期没被抓到，KI-169）。
//     逐轴后 w(0)=w0、h(0)=h0 **逐值等于 from**，h(1)=h1 ⇒ 端点天然闭合，不需要任何特判。
//
//   代价（如实登记）：形变期窗口的宽高比不再恒定 —— 它从"收起端的比例"连续走到"面板的比例"。
//     这就是用户要的"一个窗口在放大"，而不是"一个窗口被拉伸到另一个比例再跳一下"。
//     内容侧的交接由渲染器负责（逐条目飞位，D31 的 `morphT`），本函数不再掺内容的事。
//
//   ⚠ 中心仍然**线性插值**（与旧式一致）：端点中心不同（面板在块的右下方），中心若钉死在块中心
//     终态窗口就无法与包围盒重合；"中心铺开"是用户已验收的观感，本轮不动。
FloatRect FolderWindow::GrowRectF(double p, RECT from, RECT to) {
  FloatRect r{};
  const double w0 = (double)(from.right - from.left);
  const double h0 = (double)(from.bottom - from.top);
  const double w1 = (double)(to.right - to.left);
  const double h1 = (double)(to.bottom - to.top);
  if (w0 <= 0 || h0 <= 0 || w1 <= 0 || h1 <= 0) {   // 异常兜底：不猜
    r.left = (float)to.left;
    r.top = (float)to.top;
    r.right = (float)to.right;
    r.bottom = (float)to.bottom;
    return r;
  }
  const double c0x = (from.left + from.right) / 2.0;
  const double c0y = (from.top + from.bottom) / 2.0;
  const double c1x = (to.left + to.right) / 2.0;
  const double c1y = (to.top + to.bottom) / 2.0;
  // 逐轴：宽、高各自线性（p 允许 >1 = 弹簧过冲，线性外推同样成立）
  const double w = w0 + (w1 - w0) * p;
  const double h = h0 + (h1 - h0) * p;
  const double cx = c0x + (c1x - c0x) * p;
  const double cy = c0y + (c1y - c0y) * p;
  r.left = (float)(cx - w / 2.0);
  r.top = (float)(cy - h / 2.0);
  r.right = (float)(cx + w / 2.0);
  r.bottom = (float)(cy + h / 2.0);
  return r;
}

RECT FolderWindow::GrowRect(double p, RECT from, RECT to) {
  // ---- D53（2026-10-16）端点只认**恰好 0 / 恰好 1**，其余（含 p>1 与 t<0）一律走下面的等比式 ----
  //   ⚠ 旧实现是 `if (p <= 0) return from; if (p >= 1) return to;` —— 两个**单边夹取**。
  //     它把弹簧的过冲**整个吃掉**：D42 特意把 ζ 调到 0.8 要"冲过头再稳住"，
  //     而 `p ≥ 1` 这一行让 p=1.000~1.015 这几帧与终态**逐字节相同**（探针逐帧图 sha256 实测）。
  //   ⚠ 为什么必须保留"恰好 0 / 恰好 1"这两条：它们是 D38/D39 的**端点保真契约**
  //     （GrowRect(0) 逐值 == 收起端、GrowRect(1) 逐值 == 展开端），而等比式在两端
  //     **只是近似**（`w = lround(w1*s0)` 可能差 1px；且收起端用 `t = 1−progress` 表达，
  //     末帧 progress 恰为 1 ⇒ t 恰为 0）。写成 `<= 0` / `>= 1` 就会把过冲吃掉；
  //     写成 `== 0` / `== 1` 则既保住端点、又放过过冲 —— 这是本轮修法的关键一行。
  //   ⚠ 收起端的过冲表现为 **t < 0**（progress > 1）⇒ 窗口会**比收起端再小约 2.7px** 后回来；
  //     若不放过它（旧写法 `p <= 0` 直接 return from），收起端最后 ~20% 又会退化成"静止不动"，
  //     那正是本次要修的缺陷换了个方向出现。
  if (p == 0.0) return from;
  if (p == 1.0) return to;
  // ⚠ D59：几何在 `GrowRectF` 里（单一真源），这里只做**向外取整**（理由见 GrowRectF 头注释）。
  const FloatRect f = GrowRectF(p, from, to);
  RECT r{};
  r.left = (LONG)std::floor(f.left);
  r.top = (LONG)std::floor(f.top);
  r.right = (LONG)std::ceil(f.right);
  r.bottom = (LONG)std::ceil(f.bottom);
  if (r.right <= r.left) r.right = r.left + 1;
  if (r.bottom <= r.top) r.bottom = r.top + 1;
  return r;
}

// ---- D58 / D65：本段动画的**视觉行程**（px）----
//   判停判据需要把"progress 残差/速度"换算成**像素**，否则 275px 与 445px 面板会停在
//   差出 60ms 以上的不同可见位移上（用户要"效果一致"，不是"进度一致"）。
//   ⚠ D65 逐轴后，位移不再是"max(w1,h1)·Δs"，而是宽、高**各自的**变化量：
//     Δw = |w1−w0|、Δh = |h1−h0|，同一帧里看得见的位移取二者**较大值**。
//     取 max 而不是 max(w1,h1)·Δp 的意义：判停阈值（0.12px/帧、剩余 1px）本来就是"最大可见位移"
//     的口径 —— 哪条边动得多，用户就看哪条边。
//   ⚠ 必须与 `GrowRectF` 同源（KI-102 同族）：两处各写一份必然分叉，症状是"判停以为还剩 1px、
//     实际跳了 3px"。旧实现与 GrowRectF 共用 `EndpointScale`；现在共用"逐轴差值"。
double FolderWindow::TravelPx() const {
  RECT from{}, to{};
  WidgetEndpoints(&from, &to);
  const double w0 = (double)(from.right - from.left);
  const double h0 = (double)(from.bottom - from.top);
  const double w1 = (double)(to.right - to.left);
  const double h1 = (double)(to.bottom - to.top);
  if (w0 <= 0 || h0 <= 0 || w1 <= 0 || h1 <= 0) return 0.0;   // 终点异常：不启用像素判停
  return std::max(std::fabs(w1 - w0), std::fabs(h1 - h0));
}

// 两端矩形：收起态包围盒（引擎恒提供）与**展开态包围盒**。
// ⚠ 展开态包围盒不能直接读 `layout_.widget` —— 收起时它已被覆写成收起包围盒（见头文件说明）。
RECT FolderWindow::WidgetEndpoints(RECT* collapsed, RECT* expanded) const {
  *collapsed = layout_.collapsedWidgetRect;
  *expanded = expanded_ ? layout_.widget : expandedWidgetRect_;
  if (expanded->right <= expanded->left || expanded->bottom <= expanded->top) {
    *expanded = *collapsed;   // 尚未展开过：退化为收起态（不会出现动画，安全兜底）
  }
  return *collapsed;
}

// D59：动画进度 → **几何插值参数 t**（0 = 收起端，1 = 展开端）—— 单一实现。
//   展开时 progress 0→1 = 小→大；**收起时 progress 0→1 = 大→小**，所以收起要把插值反过来走。
//   整数矩形（窗口）与浮点矩形（内容）都从这里取 t，避免两处各写一遍方向判断。
double FolderWindow::AnimatedT(double progress) const {
  const bool collapsing = !expanded_ && anim_.kind() == AnimKind::Collapse;
  return collapsing ? (1.0 - progress) : progress;
}

RECT FolderWindow::AnimatedWidgetRect(double progress) const {
  RECT from{}, to{};
  WidgetEndpoints(&from, &to);
  if (from.right <= from.left || from.bottom <= from.top) return to;   // 异常兜底
  return GrowRect(AnimatedT(progress), from, to);
}

// D59：本帧**精确**动画矩形（浮点，屏幕坐标）—— 渲染器按它画内容/容器（见 Renderer.h）。
//   ⚠ 与 AnimatedWidgetRect 共享 `AnimatedT` + `GrowRectF`，只差最后一步取整：
//     两者若各写一份插值，就会出现"窗口按 A 长、内容按 B 长"的分叉（正是要消掉的病）。
FloatRect FolderWindow::AnimatedFloatRect(double progress) const {
  RECT from{}, to{};
  WidgetEndpoints(&from, &to);
  if (from.right <= from.left || from.bottom <= from.top) {
    return FloatRect{(float)to.left, (float)to.top, (float)to.right, (float)to.bottom};
  }
  return GrowRectF(AnimatedT(progress), from, to);
}

bool FolderWindow::TickAnimation() {
  if (!hwnd_) return false;
  const double t0 = anim_.Now();
  // ---- D45（2026-10-16 用户：「不锁帧率了」）**取消帧数锁定** ----
  //   改为：生长类动画（展开/收起）与翻页**共用同一条时间/弹簧驱动路径** `Advance()`。
  //
  //   为什么取消（实测证据，见 known-issues §39 KI-149/KI-152）：
  //     D35 把展开与收起**都**锁定 60 帧。但两者的**时长契约不同**（展开 500ms / 收起 360ms），
  //     而本机 120Hz ⇒ 60 帧 = 500ms。于是：
  //       · 展开 60 帧 = 500ms **恰好**符合契约（所以一直没暴露问题）；
  //       · 收起 60 帧 = 500ms，而契约是 **360ms** ⇒ **构造上就慢 39%**（实测 531~600ms）。
  //     "锁 60 帧"与"收起 360ms"在 120Hz 上**物理不可兼得**（360ms 最多显示 43 帧）。
  //   现在改为**按时长契约驱动**：弹簧的 ω₀ 由 `Omega0ForDuration(durMs)` 标定
  //     （见 Animator.cpp），停止由**几何静止判据**决定 ⇒ 实际时长落在各自契约上，
  //     帧数则**自然等于「时长 ÷ 刷新周期」**（本机 120Hz ⇒ 展开 ~60 帧、收起 ~43 帧）。
  //   附带收益：D41/D42 的**弹簧驱动**此前只作用于翻页 —— 展开/收起被帧数锁定挡住，
  //     根本走不到弹簧路径。取消锁定后它们才真正拿到弹簧曲线
  //     （⚠ 2026-10-20 起 ζ=1.0 临界阻尼 ⇒ **零过冲**；D42 的 ζ=0.80 有回弹，已作废）。
  //   ⚠ 仍保留逐帧的 `DwmFlush` 节拍（见 TickAnimation 尾部），故发帧依旧按 vsync。
  const bool changed = anim_.Advance();
  if (!changed) return false;   // 未运行或无变化 → 不重绘（零重绘的判据）

  // ---- D67（2026-10-23）修正「收起末帧圆角跳变」：终态帧必须**先重排、再按静止路径画** ----
  //   实测（`MF_TRACE_RADIUS=1`，收起末帧）：
  //     倒数第二帧  hasFill=1 morphT=0.004 conv=1 rDip=15.10 rect=59.4x59.4 vp=95.8x95.8
  //     **最后一帧  hasFill=0 morphT=0     conv=0 rDip=30.00 rect=**275**x275   vp=95x95**
  //   ⇒ 窗口已经缩到 95（= 块），但 `layout_` 仍是**展开态那一份**（LayoutEngine 只算展开包围盒，
  //     `layout.panel` 恒为 275），于是这一帧把 275 的面板容器塞进 95 的窗口：容器的圆角
  //     整个跑到窗口外，屏幕上看到的是**方角**（实测轮廓 i1=2/i3=1/i6=0，而正常帧是 9/6/3）。
  //   为什么直到现在才暴露：D66 之后收起端也画 ComposeGlass 贴图，玻璃在"方角"上更显眼；
  //     而且这条只在**动画结束那一帧**成立，逐帧采样一旦跳过末帧就永远看不到。
  //   修法：动画停下的这一帧不再走"动画路径"，改成先 `RelayoutAndRedraw()`（它按终态
  //     `expanded_` 重排，然后以静止路径画 1.0）—— 保持"一帧只画一次"，不增加提交。
  const bool justFinished = !anim_.running();

  // ---- 窗口生长（2026-10-15）：每帧把**窗口矩形**从块插值到展开包围盒 ----
  // 顺序很关键：**先改窗口尺寸/位置，再渲染** —— 否则这一帧会按旧尺寸出图，
  //   表现为"内容先变、窗口后跳"，观感上是一顿一顿的。
  // 只有展开/收起生长；翻页（Page）不动窗口（尺寸不变，只换内容）。
  if (!justFinished) {
    const AnimKind k = anim_.kind();
    if (k == AnimKind::Expand || k == AnimKind::Collapse) {
      // ---- KI-290：窗口 = **固定画布**（两端并集 + margin），整段动画只设一次 ----
      //   旧写法每帧 `SetWindowPos(AnimatedWidgetRect(p) + margin)`，代价见 AnimCanvas() 的说明：
      //   WIC 位图 / D2D RT / DIB / ULW 表面 / 窗口重排 五项每帧重做。
      //   现在窗口在 Start 那一帧就到位（`RelayoutAndRedraw` 负责），这里只做**幂等守卫**：
      //   尺寸或位置不符才设 —— 正常情况下整段动画一次都不会进 if。
      const RECT c = InflateByShadow(AnimCanvas());
      const int cw = (int)(c.right - c.left);
      const int ch = (int)(c.bottom - c.top);
      if (cw > 0 && ch > 0) {
        const RECT cur = rect();
        if (cur.left != c.left || cur.top != c.top || cur.right != c.right ||
            cur.bottom != c.bottom) {
          selfMoving_ = true;   // 屏蔽 WM_WINDOWPOSCHANGED 把"生长"误记成"用户拖动"
          SetWindowPos(hwnd_, nullptr, c.left, c.top, cw, ch,
                       SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
          selfMoving_ = false;
          ++animCanvasResizes_;   // 实测口径：正常应恒为 1（Start 帧），>1 = 有东西在改画布
        }
      }
    }
  }

  // 本帧按动画进度重绘（终态帧改由 RelayoutAndRedraw 走静止路径，见上）
  if (justFinished) {
    RelayoutAndRedraw();
    // ---- 2026-10-28（KI-231①）：兑现"生长动画期排队的点击" ----
    //   放在 justFinished（而不是帧循环出口）：探针用虚拟时钟手动驱动 TickAnimation 时
    //   也走这里 ⇒ 可确定性断言，不必依赖真实计时（KI-199 的教训）。
    if (pendingLaunchCell_ >= 0) {
      const int cell = pendingLaunchCell_;
      const bool admin = pendingLaunchAdmin_;
      pendingLaunchCell_ = -1;
      pendingLaunchAdmin_ = false;
      Log::Info(L"KI-231①: 动画落定 → 执行排队的点击（格 #" + std::to_wstring(cell) + L"）");
      if (expanded_ && CellToItemIndex(cell) >= 0) {
        ++growClickFlushCount_;
        LaunchCell(cell, admin);
      }
    }
  } else {
    UpdateLayeredContent(anim_.progress());
  }

  // ---- 帧对齐（设计 §7.8 / UI-v4 §7「动画期间 DwmFlush() 对齐垂直同步」）----
  // ⚠ 2026-10-14 如实记录一条**存疑项**（调研所得，非本机实测结论）：
  //   微软文档对 DwmFlush 的定义是"阻塞调用者直到**下一次 Present**……等待**调用方排队的
  //   DirectX 变更**被画到屏幕"（`DwmApi.h` / MSDN `DwmFlush`）。**没有任何文档说它能给
  //   GDI + UpdateLayeredWindow 的内容配帧。** 契约既然明确要求，这里就照调（不悄悄省掉），
  //   同时把"它到底有没有影响帧节奏"变成**可测量**的事实（见下方帧间隔统计与
  //   `--test-widget` 的开/关对照），而不是靠推断。
  // ⚠ 2026-10-15（B7c 诊断）：把本帧拆成 **工作** 与 **DwmFlush 等待** 两段分别累计 ——
  //   判"要再提帧率该削哪里"必须知道这两者的比例（实测：工作 ~3ms、flush ~5.5ms）。
  const double tFlush0 = anim_.Now();
  if (!dwmFlushDisabled_) DwmFlush();
  const double tFlush1 = anim_.Now();
  sumFlushMs_ += (tFlush1 - tFlush0);
  sumWorkMs_ += (tFlush0 - t0);

  const double t1 = anim_.Now();
  lastFrameMs_ = t1 - t0;
  // 帧间隔（相邻两帧起点之差）——DwmFlush 若真的在"等垂直同步"，这一项会稳定在刷新周期附近；
  //   若它毫无作用，这一项与 CPU 耗时同量级。两者之差就是"它到底做了什么"的判据。
  if (hasPrevFrameStart_) {
    const double interval = t0 - prevFrameStartMs_;
    if (interval > maxFrameIntervalMs_) maxFrameIntervalMs_ = interval;
    sumIntervalMs_ += interval;
    ++intervalCount_;
  }
  // ---- D54：逐帧原始样本（探针据此算"分布"，平均值量不出抖动 —— 见头文件 frameSample 说明）----
  //   ⚠ `intervalMs` 与上面刚算的**同一口径**（相邻两帧起点之差），不另算一份（避免两处口径分叉）；
  //     D54 探针的判别量由它派生：**抖动率**（间隔 >1.5×刷新 ∧ 该间隔内位移可见）与
  //     可见运动样本的间隔中位数；**节拍源**计数另记（见 WM_TIMER 处）。
  //   ⚠ 这里**不再**记 `cRefresh`：它被实测证明是按需合成计数（差值恒 1），当"上屏保持帧数"是
  //     假判据 —— 见本文件顶部 `SampleCompositionRefresh` 的删除留痕。
  //   记在 `prevFrameStartMs_ = t0` **之前**：要用到上一帧的起点。
  if (frameSampleCount_ < kMaxFrameSamples) {
    FrameSample& s = frameSamples_[frameSampleCount_++];
    s.intervalMs = hasPrevFrameStart_ ? (t0 - prevFrameStartMs_) : 0.0;
    s.progress = anim_.progress();
  }
  prevFrameStartMs_ = t0;
  hasPrevFrameStart_ = true;
  ++framesInWindow_;
  sumFrameMs_ += lastFrameMs_;
  if (lastFrameMs_ > 16.7) ++overBudgetFrames_;
  if (lastFrameMs_ > maxFrameMs_) maxFrameMs_ = lastFrameMs_;

  if (!anim_.running()) {
    // B7a-2：收起动画结束 ⇒ 退订（展开态则保持，面板开着时要继续跟随桌面变化）
    if (!expanded_) StopBackdropCapture();
    // 动画结束：落定终态（progress 已到 1，再画一帧确保是完整画面）
    // ⚠ 2026-10-15（B7c）：把**平均帧耗时/平均帧间隔**一并落进日志 —— 判"帧数被什么限制"
    //   要看的是这两个数：帧耗时小、间隔大 ⇒ 瓶颈在**唤醒节拍**（定时器粒度/vsync 对齐），
    //   不在计算量（v8 §B.5 原假设"瓶颈在每帧固定开销"就是被这组数否证的）。
    wchar_t buf[420]{};
    const double n = (framesInWindow_ > 0) ? (double)framesInWindow_ : 1.0;
    // 把**本段实际时长**也打进去：帧数的"上限"取决于时长 × 刷新率，
    //   工具（measure-fps.ps1）据此算达成率 —— 否则时长一改（D30: 300→500ms）达成率就成了假数。
    //   ⚠ 2026-10-21：反向接续段的时长是**按剩余距离缩放**的（可能是 171ms 而不是 360ms），
    //     故这里用 `effectiveDurationMs()`；`durationMs()` 仍回标称契约值（探针断言用）。
    // ---- D54：末尾追加两个字段（**只追加在行尾**：measure-fps.ps1 / measure-frame-jitter.ps1
    //   都按字段名匹配这一行，插在中间会让它们的正则失配）----
    //   · `节拍源=WM_TIMER×N`：N = "本段动画被定时器唤醒驱动的次数"。**真实路径自证**：
    //     D54 之后应为 **1**（进入自走循环即摘表）；D54 之前每次唤醒都算 ⇒ **20+**。
    //     这是唯一能**从产品日志**直接看出"节拍由谁给"的数（平均间隔做不到：尾部合法停顿
    //     会把均值抬到 ~10ms，新旧都差不多 —— 这正是旧判据"平均 ≤14ms"不敏感的原因）。
    //   · `样本=M`：逐帧样本条数（探针判据的数据源；产品侧只作可观测性留痕）。
    swprintf_s(buf, L"FolderWindow: 动画结束 kind=%d 时长=%dms frames=%lld 平均帧耗时=%.1fms 最大=%.1fms "
                     L"平均间隔=%.1fms 最大=%.1fms 其中工作=%.1fms 等vsync=%.1fms 超预算=%lld "
                     L"节拍源=WM_TIMER×%d 样本=%d 渲染=%.2fms 提交=%.2fms 泵消息=%.2fms 迭代=%.2fms "
                     L"动画期WM_PAINT(收到=%d/跳过=%d) 画布resize=%d",
               (int)anim_.kind(), anim_.effectiveDurationMs(), framesInWindow_, avgFrameMs(), maxFrameMs_,
               avgFrameIntervalMs(), maxFrameIntervalMs_, sumWorkMs_ / n, sumFlushMs_ / n,
               overBudgetFrames_, timerWakeDrives_, frameSampleCount_,
               sumRenderMs_ / n, sumSubmitMs_ / n, sumPumpMs_ / n, sumIterMs_ / n,
               paintDuringAnimCount_, paintSkippedDuringAnim_, animCanvasResizes_);
    Log::Info(buf);
    // ---- D77：落定后补抓背板（在统计行之后调 ⇒ 不污染本段的时长/帧数实测）----
    if (desktopSvc_) desktopSvc_->SetAnimating(false);
    if (expanded_) RefreshBackdropWhenIdle();
    // ---- D53：删掉这里的第二次 `UpdateLayeredContent(1.0)` ----
    //   ⚠ 旧代码在本段末尾又画了一帧"终态"，但**上面第 552 行画的已经是同一帧**：
    //     `AdvanceTo()` 判停时已经调过 `Finish()`（progress_ 精确置 1），且此刻
    //     `anim_.running()` 已为 false ⇒ 552 行走的是同一条"静止路径"、同一个 origin。
    //     实测每次动画白花一次完整渲染（D2D + DIB + ULW，本机 ~3~9ms/帧）。
    //   ⚠ 留着它还**掩盖过**一个问题：这多出来的一帧在 `DwmFlush()` 之后才提交，
    //     于是"末尾帧率尖峰"里混着一次纯浪费的提交，诊断时容易误读（ProbeWidget 1213 行
    //     那段注释就在解释这个尖峰"不可见"）。
    // ---- KI-187（2026-10-18 实测）：动画结束必须**重建内部/外部判据** ----
    //   现象：动画期间 glass = 插值矩形，结束时窗口落到终态但**不重排**（RelayoutAndRedraw
    //   只在状态切换/DPI/拖动时调）⇒ panelShape_ 仍停在动画最后一帧的插值矩形上。
    //   后果：面板四角内侧被判成"外部"（点击会被收起），而中心仍算内部 —— 用户看到的
    //   "面板明明在，点边角却缩回去"。修法：结束帧调一次 DrawGlassRect 同源的重建。
    RebuildPanelShape();
  }
  return true;
}

// ---- B4j：收起态**格口**边长（px）。缓存缺失时当场查询（Create 前的极端路径兜底）----
//   查询本身带缓存，反复调用无额外开销；失败时回退 96 DIP（QueryWidgetIconSizePx 已处理）。
//   ⚠ 返回值 = fromShell；尺寸从 outPx 参数拿（与 Create 处同一教训）。
int FolderWindow::CollapsedPx() const {
  if (collapsedPx_ > 0) return collapsedPx_;
  int px = 0;
  collapsedFromShell_ = mf::QueryWidgetIconSizePx(dpi_, &px, &collapsedFromShell_);
  collapsedPx_ = px;
  return px;
}

// ---- B4k：收起态**块**（图形）边长（px）。同上，惰性查询。
int FolderWindow::BlockPx() const {
  if (blockPx_ > 0) return blockPx_;
  int px = 0;
  blockFromRegistry_ = mf::QueryDesktopIconGraphicSizePx(dpi_, &px, &blockFromRegistry_);
  blockPx_ = px;
  return px;
}

// ---- B7b-4a（2026-10-28）：外投影的边距与窗口矩形 ----
//   语义："窗口矩形 = 内容包围盒 + 2×margin"。margin = 0 时退化为旧契约（逐值不变）。
//   为什么把"膨胀"抽成一个函数：窗口矩形有**四处**写入点（重排、动画帧、提交资源、
//   渲染输入），其中任何一处忘了加 margin，都会出现"投影被裁掉一半"或"位图比窗口大"。
int FolderWindow::ShadowMarginPx() const { return mf::DipToPx(shadowMarginDip_, dpi_); }

RECT FolderWindow::InflateByShadow(RECT r) const {
  const int m = ShadowMarginPx();
  if (m > 0) InflateRect(&r, m, m);
  return r;
}

// ---- KI-290：动画期固定画布 = 两端矩形的并集（见头文件说明）----
//   ⚠ 必须是**并集**而不是"终点"：`GrowRectF` 连**中心**一起插值，内容会横向/纵向划过屏幕；
//     只取一端会把另一端的中间帧裁掉（收起时尤其明显：t=0 的内容是整块面板）。
//   ⚠ 本函数是"画布"的唯一真源：TickAnimation / RelayoutAndRedraw / UpdateLayeredContent
//     三处都必须问它，各自算一份必然分叉（KI-102 家族）。
RECT FolderWindow::AnimCanvas() const {
  if (!anim_.running()) return RECT{};
  const AnimKind k = anim_.kind();
  if (k != AnimKind::Expand && k != AnimKind::Collapse) return RECT{};
  RECT from{}, to{};
  WidgetEndpoints(&from, &to);
  if (from.right <= from.left || from.bottom <= from.top) return RECT{};
  if (to.right <= to.left || to.bottom <= to.top) return RECT{};
  RECT u{};
  u.left = (std::min)(from.left, to.left);
  u.top = (std::min)(from.top, to.top);
  u.right = (std::max)(from.right, to.right);
  u.bottom = (std::max)(from.bottom, to.bottom);
  return u;
}

void FolderWindow::SetShadowMarginDip(int dip) {
  const int v = (dip > 0) ? dip : 0;   // 负值无意义（内缩不是这套机制）
  if (v == shadowMarginDip_) return;
  shadowMarginDip_ = v;
  Log::Info(L"B7b-4a: 外投影边距 → " + std::to_wstring(v) + L" DIP（" +
            std::to_wstring(ShadowMarginPx()) + L" px）");
  RelayoutAndRedraw();
}


// ---- D32：面板格边长（px，**方形**）----
//   与吸附共用**同一个** DesktopGrid 查询（同一份进程内缓存 ⇒ 不增加跨进程调用）。
//   只读、带超时、失败不重试 —— 全部约束沿用 DesktopGrid 的契约，这里不再重复实现。
//   返回 0 = "未采用格步"（引擎据此走旧契约回退），**不是**"格边长为 0"。
//   ⚠ 为什么取 **min(stepX, stepY)**（用户 2026-10-15「让大框和小框一样是正方形的」）：
//     · 桌面格步非方形（本机 95×128，纵向那 33px 是名称行空间）；要方形必须二选一。
//     · 取 min ⇒ **横向仍逐像素对齐桌面列**；取 max 则横向比桌面列宽（3 列 384px > 桌面 3 格 285px）。
//     · 与 `QueryWidgetIconSizePx` 的既有口径一致（挂件是正方块，取 min 保证不越过任何一格的边界）。
int FolderWindow::TileStepPx() const {
  mf::GridStep step{};
  const bool ok = mf::QueryDesktopIconSpacing(dpi_, &step);
  if (!ok || step.cx <= 0 || step.cy <= 0) return 0;   // 失败/非法 ⇒ 0（不静默当成"很小的格"）
  return (step.cx < step.cy) ? step.cx : step.cy;
}

void FolderWindow::RelayoutAndRedraw(bool skipContentIfUnchanged) {
  if (!hwnd_) return;
  dpi_ = mf::DpiForWindow(hwnd_);

  // ---- 布局（B4 切片 1 的 LayoutEngine：纯计算，含边缘避让）----
  RECT w = rect();   // 仅用于诊断日志里的"窗口当前矩形"
  LayoutInput in;
  in.grid = grid_;
  in.itemCount = (int)items_.size();
  in.currentPage = currentPage_;
  // 锚点取**窗口左上角的持续记录**（lastPos_），不要用 rect() 反推：
  //   向下展开时二者恰好重合，但面板一旦被 clamp/翻到上方（设计 §3 规则③），
  //   窗口左上就不再是图标块位置 —— 那时用 rect() 会把图标块也算错，命中表全歪。
  //   （曾有一个 MakeAnchor() 辅助函数走这条路，算完立即被下面三行覆盖 —— 那是死代码，
  //     已删除：留着会让读者以为锚点是从 rect() 推出来的。）
  const POINT anchorPos = hasLastPos_ ? lastPos_ : POINT{w.left, w.top};
  // B4j：锚点矩形 = 吸附**格口**边长（B4k 起格口只做吸附基准，不再是可见块尺寸）。
  //   ⚠ 展开面板的尺寸公式（UI-v3 §6）完全不动 —— 用户确认"面板不变"。
  //     面板与图标之间的 gap/翻转判据仍以 LayoutEngine 内的 DIP 常量为准；
  //     锚点变大只影响"面板从哪里开始长"，避让/翻转逻辑自动适配。
  const int iconPx = CollapsedPx();
  in.anchor = RECT{anchorPos.x, anchorPos.y, anchorPos.x + iconPx, anchorPos.y + iconPx};
  // B4k：块 = 图形尺寸 + 标签文案（LayoutEngine 据此算收起态块矩形/标签/包围盒）；
  //   collapsed 状态必须传给引擎（第一轮实测教训：不传会让展开态包围盒被缩成块∪标签）。
  in.graphicPx = BlockPx();
  in.label = label_.c_str();
  in.collapsed = !expanded_;
  in.workArea = mf::WorkAreaForPoint(anchorPos);
  in.dpi = dpi_;
  // ---- D32：面板格边长 = 桌面格步的**方形口径**（px）；失败/非法 ⇒ 保持 0 ⇒ 引擎回退旧契约 ----
  //   ⚠ 这里刻意**不做**"失败就用 96/取整"之类的补救：回退到旧契约至少自洽（面板仍是个规整矩形），
  //     而拿一个来路不明的数去"对齐"只是自欺（观感仍是"对不上"）。
  //   ⚠ 方形口径下两轴同值 ⇒ tileStepX / tileStepY 都填同一个数（引擎另有 min 兜底，两处一致）。
  {
    const int s = TileStepPx();
    if (s > 0) {
      in.tileStepX = s;
      in.tileStepY = s;
    }
  }

  LayoutResult lay = LayoutEngine::Compute(in);
  if (!lay.ok) {
    Log::Error(L"FolderWindow: LayoutEngine 返回无效布局，保持原状不重绘");
    return;
  }
  layout_ = lay;
  currentPage_ = lay.page;

  // ---- 窗口尺寸 = 包围盒 ----
  // ⚠ LayoutEngine **只算展开态**（LayoutInput 里没有 collapsed 字段，这是刻意分工）：
  //   `layout_.widget` 永远是"图标 ∪ 面板"的展开包围盒。收起态必须由本类自己决定 ——
  //   首版偷懒直接用 layout_.widget，实测探针当场抓出两个假象：① Create() 时条目还没喂进来
  //   （items_ 为空 → 走空态分支 → 窗口建成 280×300 而非 96×96）；② 收起时窗口不回缩。
  int bw = 0;
  int bh = 0;
  if (expanded_) {
    bw = lay.widget.right - lay.widget.left;
    bh = lay.widget.bottom - lay.widget.top;
    if (bw <= 0 || bh <= 0) {
      Log::Error(L"FolderWindow: 展开包围盒非正，拒绝改尺寸 " + std::to_wstring(bw) + L"x" +
                 std::to_wstring(bh));
      return;
    }
  } else {
    // 收起态：窗口 == LayoutEngine 的收起包围盒（块 ∪ 标签，B4k 覆盖式重算已写入 lay.widget）。
    //   无标签时它恰等于块矩形（与旧"窗口==图标块"行为一致）。
    bw = lay.widget.right - lay.widget.left;
    bh = lay.widget.bottom - lay.widget.top;
    if (bw <= 0 || bh <= 0) {
      bw = bh = BlockPx();
      layout_.widget = lay.icon;
      Log::Warn(L"FolderWindow: 收起包围盒异常，回退块尺寸 " + std::to_wstring(bw) + L"px");
    }
  }
  {
    // 诊断日志：DPI / 窗口 / 锚点 / **工作区** / 目标包围盒 / 翻转 一起打 ——
    //   缺了 workArea 这一项，上一轮排查"拖到底部不翻转"时只能靠推断（现在一眼可见）。
    //
    // ---- 2026-10-31：**拖动中不打这条**（拖动卡顿的主因之一）----
    //   `Log::Write` 每条都 fflush，而这条 420 字符。拖动时 WM_MOUSEMOVE 每像素一条 ⇒
    //   每帧一次同步磁盘刷写：实测把 1:1 跟手的窗口拖动压成一跳一跳。
    //   拖动期间的几何变化已由"超过阈值 / 松手吸附"两条日志（各一次）覆盖，排障信息不丢。
    if (!skipContentIfUnchanged) {
      wchar_t d[420]{};
      _snwprintf_s(d, _TRUNCATE,
                   L"FolderWindow: relayout dpi=%u work=(%d,%d)-(%d,%d) win=(%d,%d)-(%d,%d) anchor=(%d,%d)-(%d,%d) 目标包围盒=%dx%d expanded=%d items=%d panel=(%d,%d)-(%d,%d) clamp(LTRB)=%d%d%d%d",
                   dpi_, in.workArea.left, in.workArea.top, in.workArea.right, in.workArea.bottom,
                   w.left, w.top, w.right, w.bottom,
                   in.anchor.left, in.anchor.top, in.anchor.right, in.anchor.bottom,
                   bw, bh, expanded_ ? 1 : 0, (int)items_.size(),
                   lay.panel.left, lay.panel.top, lay.panel.right, lay.panel.bottom,
                   lay.clampedL ? 1 : 0, lay.clampedT ? 1 : 0, lay.clampedR ? 1 : 0, lay.clampedB ? 1 : 0);
      mf::Log::Info(d);
    }
  }
  // 位置用**并集包围盒**（不是锚点）—— 理由见上。
  // ⚠⚠ 必须用**成员 `layout_.widget`**，不能用局部 `lay.widget`：收起态刚把 `layout_.widget`
  //    覆盖成图标矩形，而 `lay.widget` 仍是展开包围盒 ⇒ 收起态窗口会被放到**面板**的位置
  //    （实测日志实证：win=(1515,…) 而 anchor=(1800,…)，差 285px；用户看到"图标在 A、窗口在 B"，
  //    拖动时视觉上图标不动、像是"卡死"）。
  // ⚠ 并且必须**屏蔽 WM_WINDOWPOSCHANGED 对锚点的覆写**：引擎自己重排会移动窗口，
  //   若那次移动被当成"用户放置"，锚点会被带偏（向上翻转时偏整整"面板高+间隙"）。
  //   实测证据：修复窗口原点后，DragBy 的位移基准被污染 430px（= panelH 420 + gap 10）。
  // ⚠ 2026-10-15（修"收回 bug"）：**动画进行中，窗口矩形必须由动画插值决定**，
  //   不能用"当前状态"的包围盒 —— 收起时 `expanded_` 已 false ⇒ `layout_.widget`
  //   就是收起包围盒 ⇒ 窗口会在**第一帧直接缩到最小**，动画只剩内容在淡变（观感很跳）。
  //   这里与 TickAnimation 走**同一个函数** AnimatedWidgetRect()，两端一致。
  RECT winRect{layout_.widget.left, layout_.widget.top, layout_.widget.left + bw,
               layout_.widget.top + bh};
  if (anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
    // ---- KI-290：动画期窗口 = 固定画布（两端并集）----
    //   与 TickAnimation 走**同一个函数**（AnimCanvas），两端一致；这里负责"Start 那一帧就把
    //   画布铺开"，之后整段动画 TickAnimation 的幂等守卫不会再有动作。
    const RECT c = AnimCanvas();
    if (c.right > c.left && c.bottom > c.top) winRect = c;
  }
  selfMoving_ = true;
  // B7b-4a：窗口比内容大一圈（四周各 shadowMarginPx），那圈只承载外投影
  const RECT winRectOut = InflateByShadow(winRect);
  SetWindowPos(hwnd_, nullptr, winRectOut.left, winRectOut.top,
               winRectOut.right - winRectOut.left, winRectOut.bottom - winRectOut.top,
               SWP_NOZORDER | SWP_NOACTIVATE);
  selfMoving_ = false;
  // 展开态的包围盒**记一份缓存**（收起动画的起点，见头文件说明）
  if (expanded_) expandedWidgetRect_ = layout_.widget;

  BuildHitTable();
  // KI-187：命中表与"可见玻璃形状"必须在**同一次重排**里一起更新
  //   （窗口位置/DPI/面板尺寸都在上面变了；这里晚一步，收起判据就会对着旧几何）。
  RebuildPanelShape();

  // ---- 2026-10-31（用户：「拖动卡顿、不跟手」）：拖动期**能只移就不画** ----
  //   整条拖动路径原先每次 WM_MOUSEMOVE 都跑一遍"布局 → Renderer（逐像素玻璃 + 文字）
  //   → UpdateLayeredWindow(memcpy 整幅)"。实测这才是跟手性的瓶颈：窗口位置已经变了，
  //   但屏幕上要等这一帧画完才刷新，鼠标与窗口之间就积累出可见的延迟。
  //
  //   关键观察：拖动**不改变内容相对窗口的几何** —— 面板永远以块中心为中心、格子相对面板固定，
  //   所以整幅位图可以原样复用，只需要 SetWindowPos 平移窗口（分层窗移动由 DWM 直接重定位）。
  //   ⇒ 判据 = "窗口尺寸不变 + 面板相对窗口的偏移不变"。
  //
  //   两个必须有的守卫：
  //     · **有背板快照时不能跳过** —— 玻璃要采样"新位置的桌面"，位图不能跟着窗口平移
  //       （D74 起产品无背板，这条是给将来恢复读屏留的正确性边界）；
  //     · 动画进行中不跳过 —— 那一帧的位图是插值几何，尺寸判据本来就会变，显式排除更安全。
  if (skipContentIfUnchanged && !anim_.running()) {
    const int ow = winRectOut.right - winRectOut.left;
    const int oh = winRectOut.bottom - winRectOut.top;
    const int relL = layout_.panel.left - winRect.left;
    const int relT = layout_.panel.top - winRect.top;
    bool hasBackdrop = false;
    {
      std::lock_guard<std::mutex> lk(backdropMu_);
      hasBackdrop = backdropCur_ && !backdropCur_->empty();
    }
    const bool sameSize = drawnValid_ && ow == drawnW_ && oh == drawnH_;
    const bool sameRel = !expanded_ || (relL == drawnRelL_ && relT == drawnRelT_);
    if (sameSize && sameRel && !hasBackdrop) {
      ++dragSkipRedrawCount_;   // 观测：这条优化真的走到了（探针据此断言，不靠注释自证）
      return;   // 位图与窗口位移无关 ⇒ 直接复用上一帧，窗口已经在上面移到位了
    }
  }

  UpdateLayeredContent(anim_.running() ? anim_.progress() : 1.0);
  MaybePrewarmBackdrop();
}

void FolderWindow::BuildHitTable() {
  // hitTable_[0] = 图标块；[1] = 面板（展开态才有）；其后 = 当前页条目格
  hitTable_.clear();
  hitTable_.push_back(layout_.icon);
  if (expanded_) {
    hitTable_.push_back(layout_.panel);
    for (int i = 0; i < layout_.itemsOnPage && i < layout_.cellCount; ++i) {
      hitTable_.push_back(layout_.cells[i]);
    }
  }
}

// ---- KI-187：展开态的"内部/外部"判据 ----
//
// 用户口径（2026-10-18，两次纠正后定稿）：
//   **「在展开后的内部任何地方点击都不能收起，只有点击外部才会收起。」**
//   ⇒ "内部" = **整个面板矩形**（不是圆角内缩后的形状，也不是窗口残留的留白）；
//      "外部" = 面板矩形之外（含挂件几何之外的一切）。
//
// 为什么必须改（两次都实测复现，不是推断）：
//   ① **原图标位置点一下就收起** —— `HitTestPart` 里 `layout_.icon`（锚点格）的判定
//      **排在面板前面**，而展开态面板以块中心为中心、把锚点整个盖住 ⇒ 点"同一位置"
//      先命中 `IconTile` ⇒ `ToggleExpand()` ⇒ 收起。用户报的正是这一条。
//      修法：**展开态不认 icon**（锚点已被面板覆盖），顺序改为 条目格 → 面板 → 外部。
//   ② 上一版把"圆角外侧"也算外部 ⇒ 面板四角的内部点击会被收起，与"内部任何地方"冲突。
//      修法：**面板形状 = 完整矩形**（不再内缩圆角），见 RebuildPanelShape。
//
// 坐标口径（实测确认）：layout_.panel 是**屏幕坐标**（LayoutEngine 以 anchorPos 为输入，
//   RelayoutAndRedraw 里 anchorPos = 屏幕坐标 lastPos_）。
// 动画期：展开/收起期间画的玻璃 = AnimatedWidgetRect(进度)（按窗口矩形缩放），
//   故"内部"取当前**画出来的**玻璃矩形，而不是终态 panel —— 否则刚展开就整块可点、
//   刚收起却整块算外部，两种都与看到的画面不符。
void FolderWindow::RebuildPanelShape() {
  panelShape_.active = false;
  if (!hwnd_) return;
  RECT pr = GlassRect();
  if (pr.right <= pr.left || pr.bottom <= pr.top) return;   // 面板无效 ⇒ 回落窗口矩形口径
  // 内部 = 面板矩形 ∩ 窗口矩形（面板被工作区 clamp 推开时，窗口内的面板部分才是内部）
  const RECT win = rect();
  const RECT box{(std::max)(pr.left, win.left), (std::max)(pr.top, win.top),
                 (std::min)(pr.right, win.right), (std::min)(pr.bottom, win.bottom)};
  panelShape_.active = true;
  panelShape_.box = box;     // 空矩形（无交集）⇒ 窗口内一律算外部，语义自洽
  // 圆角不再参与命中（用户口径 = 完整矩形内部都算内部）。字段保留只为诊断输出。
  panelShape_.rx = (int)mf::LayoutEngine::ScaleDip(Renderer::kPanelRadiusDip, dpi_);
  panelShape_.k = 0;
}


bool FolderWindow::PanelContainsForTest(const RECT& panelInsideWindow, UINT, POINT pt) {
  // 与产品同一个判据：**矩形内即内部**（圆角不参与，见 RebuildPanelShape 的用户口径）。
  return PtInRect(&panelInsideWindow, pt) != FALSE;
}


FolderWindow::HitPart FolderWindow::HitTestPart(POINT ptScreen, int* cellIndex) const {
  if (cellIndex) *cellIndex = -1;
  if (!hwnd_) return HitPart::None;
  // ---- 2026-10-21：生长/收缩动画期间，命中区 = **当前画出来的窗口矩形** ----
  //   为什么必须单独一条（用户可见的误操作）：窗口逐帧长大，但 `hitTable_` 是**终态**
  //   几何（BuildHitTable 只在重排时建一次），而面板以块中心为中心 ⇒ 终态的中间格
  //   恰好盖住"原来图标那一点"。于是展开动画中再点一下图标，会命中 `cells[4]`
  //   ⇒ 走 BeginInternalDrag/CommitInternalDrag（甚至启动条目），而用户以为自己
  //   只是"又点了一下文件夹"。收起方向同理（窗口还大、块已小，命中会落到块外）。
  //   ⇒ 生长期间只认"当前玻璃"：里面一律算内部（不收起、也不启动任何条目），
  //     外面算外部（展开态 → 收起）。条目/拖动从**动画结束后**才开始，语义最稳。
  if (anim_.running() && (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
    RECT g = AnimatedWidgetRect(anim_.progress());
    if (g.right <= g.left || g.bottom <= g.top) g = rect();   // 异常兜底：退回窗口矩形
    return PtInRect(&g, ptScreen) ? HitPart::Panel : HitPart::None;
  }
  // ---- KI-187（2026-10-18，用户两次纠正后定稿）----
  // 用户口径：**展开后的内部任何地方点击都不能收起，只有点击外部才收起。**
  //   "内部" = 整个面板矩形；"外部" = 面板矩形之外。
  //
  // ⚠⚠ 原来这里的第一行是 `if (PtInRect(&layout_.icon, pt)) return HitPart::IconTile;`，
  //   而展开态面板**以块中心为中心**把锚点整个盖住 ⇒ 点"原来图标那个位置"先命中 IconTile
  //   ⇒ WM_LBUTTONUP 走 `ToggleExpand()` ⇒ **点内部却收起**。这正是用户反复报的现象。
  //   ⇒ 展开态**不认 icon**（锚点已被面板覆盖），判定顺序 = 条目格 → 面板 → 外部；
  //     收起态才是 icon 优先（那时面板不存在，点块就是要展开/拖动）。
  if (!expanded_) {
    // ---- KI-234（2026-10-27，用户上报「鼠标交互不灵敏」）：命中区 = **块 ∪ 标签** ----
    //   修前只认 `layout_.icon`（图形块）—— 但收起态窗口矩形是 LayoutEngine 算出的
    //   "块 ∪ 标签"包围盒，标签带（块下方约 30px）**在窗口里却不在命中区** ⇒
    //   点文件夹名字既不展开、也不拖动、也没有任何日志，纯死区。
    //   用户手最自然的落点恰恰是"名字"，所以这条比它的面积更显眼。
    //   改成 `layout_.widget`（= 收起态窗口矩形）后：点名字 = 点图标（同一语义，含右键菜单）。
    //
    // ---- 2026-10-31（用户：「点击后要能立即触发，不要点两次」）：命中区再补上**投影边距** ----
    //   窗口 = 内容包围盒 + 四周 margin（B7b-4a）。分层窗的透明像素**照样收鼠标**，
    //   所以那圈 margin 是"点得到、但没人理"的死区：它在视觉上紧贴图标（10 DIP ≈ 12px），
    //   用户按下的点经常正好落在里面 ⇒ 一次点击被吞，必须再点一次（这就是"不灵敏"的实感）。
    //   ⇒ 收起态命中区 = `layout_.widget` 外扩同一个 margin（= 窗口矩形）。
    //     展开态不受影响（走下面的 Cell / Panel / 外部三分支，语义仍是 KI-187 的"内部不收起"）。
    RECT hit = InflateByShadow(layout_.widget);
    if (PtInRect(&hit, ptScreen)) return HitPart::IconTile;
  }
  for (size_t i = 2; i < hitTable_.size(); ++i) {
    if (PtInRect(&hitTable_[i], ptScreen)) {
      if (cellIndex) *cellIndex = (int)i - 2;
      return HitPart::Cell;
    }
  }
  // 面板：**完整矩形**（圆角不参与命中 —— 用户口径"内部任何地方都不收起"）
  if (expanded_) {
    if (panelShape_.active) {
      if (panelShape_.contains(ptScreen)) return HitPart::Panel;
    } else if ((layout_.panel.right - layout_.panel.left) > 0 &&
               PtInRect(&layout_.panel, ptScreen)) {
      // 形状未就绪（理论上只在 hwnd 未建或面板无效时）：回落面板矩形口径，绝不丢"内部"
      return HitPart::Panel;
    }
  }
  return HitPart::None;
}

FolderWindow::MenuKind FolderWindow::MenuKindForPoint(POINT ptScreen, int* cellIndex) const {
  int cell = -1;
  const HitPart part = HitTestPart(ptScreen, &cell);
  if (cellIndex) *cellIndex = cell;
  switch (part) {
    case HitPart::Cell:
      return MenuKind::Item;
    case HitPart::Panel:
      // 展开态的空白/圆角内部：面板级操作
      return MenuKind::Panel;
    case HitPart::IconTile:
      // 收起态图标块：UI-v8 §5 明确「与面板菜单同源」（否则"设置/新建/退出"在收起态没有入口，
      //   A24 的三入口也就少了一个）
      return MenuKind::Panel;
    case HitPart::None:
    default:
      return MenuKind::None;
  }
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

void FolderWindow::DragBy(POINT screenDelta) {
  // 探针用：与真实鼠标走**同一条**代码路径（不是另抄一份），否则"程序化测过"证明不了"鼠标能用"。
  if (!hwnd_) return;
  // ⚠ 位移基准必须是**锚点（lastPos_）**，不能用 rect()：
  //   展开态（尤其向上翻转/水平 clamp 后）rect() 是**并集包围盒**，其左上角不是图标位置。
  //   实测证据：窗口改放 widget 原点后，用 rect() 当基准会使 DragBy 少走一个"面板高+间隙"。
  RECT w = rect();
  const POINT base = hasLastPos_ ? lastPos_ : POINT{w.left, w.top};
  // B4j：夹取边界也按真实格口边长（与"完整可见"语义一致）
  const int iconPx = CollapsedPx();
  POINT want{base.x + screenDelta.x, base.y + screenDelta.y};
  const RECT work = mf::WorkAreaForPoint(want);
  lastPos_ = ClampAnchorToWorkArea(want, iconPx, work);
  hasLastPos_ = true;
  RelayoutAndRedraw();
  FollowBackdrop();               // D70：与鼠标拖动同一条跟随逻辑
}

bool FolderWindow::RenderToSurface(double expandProgress, RenderSurface* surface) {
  if (!surface) return false;
  TakeBackdropIfReady();   // D77b：探针/夹具不发消息，出图前主动取一次结果
  RenderInput in;
  in.layout = layout_;
  in.collapsed = !expanded_;
  in.dpi = dpi_;
  in.items = renderItems_;
  in.label = label_;             // B4k：收起态标签
  in.expandProgress = expandProgress;
  // 2026-10-22：直接对齐样板（Avenra 位移 + specular 镜面层 + 样板 CSS 边线/内阴影）。
  in.glassStyle = RenderInput::GlassStyle::Sample;
  // D74：产品不读屏后 GPU 玻璃层没有背板可用；内容层必须自己画玻璃体，
  //   否则 DComp 模式会出现“没有玻璃”的透明空面板。RenderGpuGlassFrame 仍会因
  //   backdropCur_ 为空直接返回，因此不会双重叠玻璃。
  in.noGlassBody = false;
  // iOS 26（2026-10-22）：折射强度交给渲染器 —— 它在出图那一刻才知道这块玻璃的精确几何，
  //   是唯一能按 (尺寸, 圆角, 强度) 缓存透镜贴图的地方。换算点仍是 theme::LookForStrength。
  in.glassStrength = (float)glassStrength_;
  in.backdropBlur = (float)backdropBlur_;   // D67
  in.glassOpacity = (float)glassOpacity_;   // D77c：终于有消费方（CPU 玻璃路径）
  in.veilStrength = (float)veilStrength_;
  in.contentDark = contentDark_;            // B7b-1：主题（浅/深/跟随系统）
  in.shadowMarginPx = ShadowMarginPx();     // B7b-4a：外投影（0 = 关闭，旧契约）
  // B7b-2：悬停/按压（收起态不做条目级反馈 ⇒ 恒 -1）
  in.hoverIndex = expanded_ ? hoverIndex_ : -1;
  in.pressIndex = expanded_ ? pressIndex_ : -1;
  // 2026-10-28（P1-3）：拖入插入位（唯一消费方在 Renderer 的条目循环之后）
  in.dropIndex = expanded_ ? dropIndex_ : -1;
  in.morphScale = morphScaleForTest_;
  // ⚠ KI-177（D56）：`in.morphSingleContent = morphSingleContentForTest_;` **已删除** ——
  //   两趟复合路径删除后该开关恒为真、不再有任何作用（详见 Renderer.h 的同名说明）。
  //   ⚠ 两处赋值点（RenderToSurface / UpdateLayeredContent）必须同步删，否则探针与产品分叉。
  // ---- B7a-2：背板（展开/动画期；不给就走保底材质）----
  std::shared_ptr<std::vector<uint8_t>> backdropKeep;
  RECT backdropRect{};
  uint64_t backdropSeq = 0;
  // ⚠ KI-229（2026-10-27）：本行**刻意保持** `capture_`（不是 `capture_ || desktopSvc_`）。
  //   实测（本轮）：改判据会让 `--test-widget` 的玻璃突然吃到真实桌面快照（该探针不注入
  //   CaptureService，桌面快照却是常驻的），直接翻红两条像素级断言（D48 文字偏移、
  //   "长名称不越出格底"）—— 探针与产品的渲染输入因此分叉。
  //   已知遗留（不在本 bug 范围）：产品里 CaptureService 启动失败会顺带让 D77 快照背板
  //   进不了渲染器；要修得同时给探针注入抓帧服务并重定基线，不能只改这一行。
  if (capture_) {
    std::lock_guard<std::mutex> lk(backdropMu_);
    backdropKeep = backdropCur_;
    backdropRect = backdropRect_;
    backdropSeq = backdropSeq_;
  }
  // iOS 26（2026-10-22）：把序号交给渲染器 —— 玻璃贴图按它精确失效，
  //   否则"背后有窗口在动但没碰到稀疏采样点"时玻璃会停在旧画面（用户感知=不实时）。
  in.backdropSeq = backdropSeq;
  if (backdropKeep && !backdropKeep->empty() && backdropRect.right > backdropRect.left) {
    in.backdrop.bgra = backdropKeep->data();
    // ⚠ 用**缓冲区**尺寸（不是 screenRect 的宽高）：宿主快照降过半分辨率
    //   （A4），两者不再相等；用错会让 stride 偏大一倍 ⇒ 越界读。
    in.backdrop.w = (backdropW_ > 0) ? backdropW_ : (backdropRect.right - backdropRect.left);
    in.backdrop.h = (backdropH_ > 0) ? backdropH_ : (backdropRect.bottom - backdropRect.top);
    in.backdrop.stride = in.backdrop.w * 4;
    in.backdrop.screenRect = backdropRect;
  }
  // 上面 morphScale 仅供探针出"三模型"对照帧；产品默认 Contain
  // ---- 2026-10-15：与 UpdateLayeredContent **同一条路径** ----
  // 定序截图必须走与产品相同的"窗口生长"逻辑，否则探针出的图是旧行为，
  //   与用户实际看到的不一致 —— 这正是本项目反复出现的"夹具与被测对象分叉"
  //   （KI-088/KI-102 同族）。growAnimForTest_ 让探针在动画器未运行时也能走这条路。
  if (growAnimForTest_ || anim_.running()) {
    const RECT r = AnimatedWidgetRect(expandProgress);
    if (r.right > r.left && r.bottom > r.top) {
      // B7b-4a：与产品路径同款（含外投影边距；margin=0 时逐值不变）
      in.viewportOverride = InflateByShadow(r);   // 本帧窗口矩形（位图尺寸必须与之一致）
      // ---- D59：内容按**精确小数**几何画（亚像素），窗口仍是整数 ----
      //   两者相差 ≤1px（GrowRect 向外取整）⇒ 多出来的边缘是透明区，不参与合成。
      in.viewportF = AnimatedFloatRect(expandProgress);
      in.morphBlockRect = layout_.collapsedWidgetRect;   // 形变起点（块∪标签）
      // ---- D40 夹具修正（2026-10-16，实测抓出）----
      //   ⚠⚠ 这里**必须**与 UpdateLayeredContent 同款地设置 `morphReversed`，
      //     否则探针出的是"反方向"的画面（内容交接方向与窗口生长方向相反）。
      //   实测证据：漏掉本行时，收起序列的前 34 帧**完全没有名称**、第 34 帧才突然出现，
      //     与代码模型（收起应"名称一开始可见、逐渐淡出"）**正好相反** ——
      //     即"夹具与被测对象分叉"（KI-088/KI-102 同族）的又一次实例。
      //   判据只能取自**与产品同向**的帧，故此处补齐。
      in.morphReversed = (anim_.running() && anim_.kind() == AnimKind::Collapse);
    }
  } else if (ShadowMarginPx() > 0) {
    // ---- B7b-4a（2026-10-28）：**静止态**同样要外扩画布 ----
    //   为什么不能省：`UpdateLayeredWindow` 会**按位图尺寸设置窗口大小** ⇒ 静止帧若仍按
    //   内容尺寸出图，窗口会在每帧静止时被缩回原尺寸（投影被裁掉、且窗口尺寸来回抖）。
    in.viewportOverride = InflateByShadow(layout_.widget);
  }
  return renderer_.Render(in, surface);
}

// ---- G4（2026-10-23）：GPU 玻璃帧（仅 DComp 模式、静止态调用）----
//   v1 = GpuGlass::RenderToCpu（GPU 渲 + 回读 ~2ms，静态帧专用）+ UpdateSubresource 上屏。
//   直渲 DComp tile（RenderToRtv 路线）在本机 d3d11.dll AV（SEH 定位 d3d11+0x151A5A），
//   待归因后再切回零拷贝。背板 = backdropCur_（模糊+未饱和），着色器自己做 saturate。
void FolderWindow::RenderGpuGlassFrame() {
  if (gpuDisabled_ || !comp_ || !comp_->ready() || !hwnd_ || !gpu_.ready()) return;

  // 1. 背板快照（互锁）
  //   ⚠⚠ 2026-11-01 修复（越界读）：`bw/bh` 必须取**缓冲区**像素尺寸，不能取 screenRect 的
  //     宽高 —— 宿主快照降过半分辨率（DesktopBackdrop.cpp 的 Downscale2），两者不相等。
  //     修前用 screenRect 算 stride ⇒ RenderToCpu 按 4 倍宽度逐行读该缓冲（堆越界）。
  //     这正是 FolderWindow.h 里那条"用 screenRect 算 w/stride ⇒ 越界读 ⇒ 启动即 SEGV"
  //     的教训在 GPU 分支被重犯；现在尺寸与缓冲在**同一个锁**里取出，保证同源。
  std::vector<uint8_t> bytes;
  RECT bdRect{};
  int bw = 0;
  int bh = 0;
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    if (backdropCur_ && backdropRect_.right > backdropRect_.left) {
      bytes = *backdropCur_;
      bdRect = backdropRect_;
      bw = (backdropW_ > 0) ? backdropW_ : (bdRect.right - bdRect.left);
      bh = (backdropH_ > 0) ? backdropH_ : (bdRect.bottom - bdRect.top);
    }
  }
  if (bytes.empty() || bw <= 0 || bh <= 0) return;   // 无背板帧：玻璃暂缺（首帧短暂）
  // 自检：缓冲字节数必须够 bw×bh×4。不够就拒画（宁可这一帧玻璃缺席，也不越界读）。
  if (bytes.size() < (size_t)bw * (size_t)bh * 4) {
    Log::Warn(L"G4: 背板尺寸与缓冲不一致（" + std::to_wstring(bw) + L"x" + std::to_wstring(bh) +
              L" 需 " + std::to_wstring((unsigned long long)bw * (size_t)bh * 4) + L"B，实际 " +
              std::to_wstring((unsigned long long)bytes.size()) + L"B），跳过本帧");
    return;
  }

  // 2. 几何（与 CPU 玻璃同源口径）
  RECT glassRect;
  float radiusPx;
  const float scale = (float)dpi_ / 96.0f;
  if (expanded_) {
    glassRect = layout_.panel;
    radiusPx = (float)Renderer::kPanelRadiusDip * scale;
  } else {
    glassRect = layout_.icon;
    radiusPx = (float)(glassRect.right - glassRect.left) / 4.0f;
  }
  const int gw = glassRect.right - glassRect.left;
  const int gh = glassRect.bottom - glassRect.top;
  if (gw <= 8 || gh <= 8) return;

  // ⚠ G4 覆盖守卫：背板矩形盖不住玻璃 ⇒ 着色器采样越界 clamp（玻璃内容错位/拉丝）。
  //   触发 FollowBackdrop 自愈（挪订阅区+帧泵），本帧跳过（玻璃用上一帧，下一帧到位）。
  if (!(glassRect.left >= bdRect.left && glassRect.top >= bdRect.top &&
        glassRect.right <= bdRect.right && glassRect.bottom <= bdRect.bottom)) {
    static bool warned = false;
    if (!warned) {
      warned = true;
      Log::Warn(L"G4: 背板 " + std::to_wstring(bw) + L"x" + std::to_wstring(bh) +
                L" 盖不住玻璃 " + std::to_wstring(gw) + L"x" + std::to_wstring(gh) +
                L"（跳过本帧，已触发重订阅）");
    }
    FollowBackdrop();
    return;
  }

  // 3. 参数 + GPU 渲（回读 CPU）
  PlateSpec spec;
  spec.w = gw;
  spec.h = gh;
  spec.radiusPx = radiusPx;
  spec.scale = scale;
  spec.look = theme::LookForStrengthAndBlur((float)glassStrength_, (float)backdropBlur_);
  GpuGlassParams p = ParamsFromLook(spec, glassRect, bdRect);
  // 透明度口径：全部由设置面板滑块驱动（G4；默认 0.68 / 0.5 = 用户迭代出的起点）。
  //   baseAlpha = 玻璃体不透明度（越低越透，rim 公式下边缘仍加深）；veil = 白纱权重系数。
  p.baseAlpha = (float)glassOpacity_;
  p.tintTopA *= (float)veilStrength_;
  p.tintBottomA *= (float)veilStrength_;
  std::vector<uint8_t> glassBgra;
  std::wstring err;
  if (!gpu_.RenderToCpu(p, bytes.data(), bw, bh, (int)bw * 4, &glassBgra, &err)) {
    Log::Warn(L"G4: GPU 玻璃渲染失败: " + err);
    return;
  }

  // 4. 上屏（内容层同款安全路径）+ 定位
  if (!comp_->PresentGlassFrame(glassBgra.data(), gw, gh)) {
    Log::Warn(L"G4: 玻璃呈现失败: " + comp_->lastError());
    return;
  }
  const RECT win = rect();
  comp_->SetGlassOffset(glassRect.left - win.left, glassRect.top - win.top);
}

DWORD RenderGpuGlassFrameGuard(FolderWindow* self, void** faultAddr) {
  __try {
    self->RenderGpuGlassFrame();
    *faultAddr = nullptr;
    return 0;
  } __except ((*faultAddr = GetExceptionInformation()->ExceptionRecord->ExceptionAddress),
              EXCEPTION_EXECUTE_HANDLER) {
    // 定位所属模块（G4 诊断）：从出错地址反查模块 + 偏移
    HMODULE mod = nullptr;
    char name[MAX_PATH] = {0};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)*faultAddr, &mod) && mod) {
      GetModuleFileNameA(mod, name, MAX_PATH);
      const char* base = strrchr(name, '\\');
      fprintf(stderr, "G4[SEH] module=%s offset=0x%llX\n",
              base ? base + 1 : name,
              (unsigned long long)((uintptr_t)*faultAddr - (uintptr_t)mod));
    }
    return GetExceptionCode();
  }
}

void FolderWindow::UpdateLayeredContent(double progress) {
  if (!hwnd_) return;
  TakeBackdropIfReady();   // D77b：结果由工作线程放好，这里搬进背板缓存
  // ---- 渲染（B4 切片 2 的 Renderer：D2D → 预乘 BGRA 缓冲）----
  RenderInput in;
  in.layout = layout_;
  in.collapsed = !expanded_;
  in.dpi = dpi_;
  in.items = renderItems_;
  in.label = label_;             // B4k：收起态标签
  in.expandProgress = progress;   // 切片 4：动画进度（1 = 终态）
  in.glassStyle = RenderInput::GlassStyle::Sample;
  // ---- G4：DComp 模式内容层不画玻璃体（GPU 玻璃层提供）；morph 期间仍用 CPU 玻璃 ----
  const bool morphingNow = anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse);
  // D74：产品不读屏后 GPU 玻璃层没有背板可用；内容层必须自己画玻璃体，
  //   否则 DComp 模式会出现“没有玻璃”的透明空面板。RenderGpuGlassFrame 仍会因
  //   backdropCur_ 为空直接返回，因此不会双重叠玻璃。
  in.noGlassBody = false;
  // iOS 26（2026-10-22）：折射强度交给渲染器 —— 它在出图那一刻才知道这块玻璃的精确几何，
  //   是唯一能按 (尺寸, 圆角, 强度) 缓存透镜贴图的地方。换算点仍是 theme::LookForStrength。
  in.glassStrength = (float)glassStrength_;
  in.backdropBlur = (float)backdropBlur_;   // D67
  in.glassOpacity = (float)glassOpacity_;   // D77c：终于有消费方（CPU 玻璃路径）
  in.veilStrength = (float)veilStrength_;
  in.contentDark = contentDark_;            // B7b-1：主题（浅/深/跟随系统）
  in.shadowMarginPx = ShadowMarginPx();     // B7b-4a：外投影（0 = 关闭，旧契约）
  // B7b-2：悬停/按压（收起态不做条目级反馈 ⇒ 恒 -1）
  in.hoverIndex = expanded_ ? hoverIndex_ : -1;
  in.pressIndex = expanded_ ? pressIndex_ : -1;
  // 2026-10-28（P1-3）：拖入插入位（唯一消费方在 Renderer 的条目循环之后）
  in.dropIndex = expanded_ ? dropIndex_ : -1;
  in.morphScale = morphScaleForTest_;
  // ⚠ KI-177（D56）：`in.morphSingleContent = morphSingleContentForTest_;` **已删除** ——
  //   两趟复合路径删除后该开关恒为真、不再有任何作用（详见 Renderer.h 的同名说明）。
  //   ⚠ 两处赋值点（RenderToSurface / UpdateLayeredContent）必须同步删，否则探针与产品分叉。
  // ---- B7a-2：背板（展开/动画期；不给就走保底材质）----
  std::shared_ptr<std::vector<uint8_t>> backdropKeep;
  RECT backdropRect{};
  uint64_t backdropSeq = 0;
  // ⚠ KI-229（2026-10-27）：本行**刻意保持** `capture_`（不是 `capture_ || desktopSvc_`）。
  //   实测（本轮）：改判据会让 `--test-widget` 的玻璃突然吃到真实桌面快照（该探针不注入
  //   CaptureService，桌面快照却是常驻的），直接翻红两条像素级断言（D48 文字偏移、
  //   "长名称不越出格底"）—— 探针与产品的渲染输入因此分叉。
  //   已知遗留（不在本 bug 范围）：产品里 CaptureService 启动失败会顺带让 D77 快照背板
  //   进不了渲染器；要修得同时给探针注入抓帧服务并重定基线，不能只改这一行。
  if (capture_) {
    std::lock_guard<std::mutex> lk(backdropMu_);
    backdropKeep = backdropCur_;
    backdropRect = backdropRect_;
    backdropSeq = backdropSeq_;
  }
  // iOS 26（2026-10-22）：把序号交给渲染器 —— 玻璃贴图按它精确失效，
  //   否则"背后有窗口在动但没碰到稀疏采样点"时玻璃会停在旧画面（用户感知=不实时）。
  in.backdropSeq = backdropSeq;
  if (backdropKeep && !backdropKeep->empty() && backdropRect.right > backdropRect.left) {
    in.backdrop.bgra = backdropKeep->data();
    // ⚠ 用**缓冲区**尺寸（不是 screenRect 的宽高）：宿主快照降过半分辨率
    //   （A4），两者不再相等；用错会让 stride 偏大一倍 ⇒ 越界读。
    in.backdrop.w = (backdropW_ > 0) ? backdropW_ : (backdropRect.right - backdropRect.left);
    in.backdrop.h = (backdropH_ > 0) ? backdropH_ : (backdropRect.bottom - backdropRect.top);
    in.backdrop.stride = in.backdrop.w * 4;
    in.backdrop.screenRect = backdropRect;
  }
  // ---- KI-229：背板"断流"计数（防回归判据，见头文件 backdropMissFrames_）----
  //   "上一帧有背板、这一帧没有" = 用户看到的一次闪动；冷启动一直没有不算。
  {
    const bool has = in.backdrop.valid();
    if (!has && hadBackdropLastFrame_) ++backdropMissFrames_;
    hadBackdropLastFrame_ = has;
  }

  // ---- 2026-10-15：窗口生长 —— 渲染原点 = **当前画布**，并告知形变起点 ----
  // 位图尺寸必须与窗口尺寸一致，否则 ULW 会把它拉伸/裁切（观感是"内容跳变"）。
  // ---- 2026-11-03（KI-290）：画布 = **两端并集**（整段动画不变），内容按 `viewportF` 动 ----
  //   这是本轮"减复杂度"的核心：动画期位图/RT/DIB/ULW 表面尺寸**恒定** ⇒ 不再每帧重建。
  //   内容几何仍逐帧变（`AnimatedFloatRect`），窗口边界对用户不可见（alpha=0 透明区）。
  if (anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
    const RECT canvas = AnimCanvas();
    if (canvas.right > canvas.left && canvas.bottom > canvas.top) {
      in.viewportOverride = InflateByShadow(canvas);
      in.viewportF = AnimatedFloatRect(progress);
      in.morphBlockRect = layout_.collapsedWidgetRect;
      // 收起时内容交接必须**反向**（见 Renderer::morphReversed 说明）
      in.morphReversed = (anim_.kind() == AnimKind::Collapse);
    }
  } else if (ShadowMarginPx() > 0) {
    // ---- B7b-4a（2026-10-28）：静止帧同样要外扩画布 ----
    //   `UpdateLayeredWindow` 会按位图尺寸设窗口大小 ⇒ 静止帧若按内容尺寸出图，
    //   窗口会在每帧静止时被缩回内容大小（投影被裁、窗口尺寸来回抖）。
    in.viewportOverride = InflateByShadow(layout_.widget);
  }

  RenderSurface s;
  const double tRender0 = anim_.Now();
  if (!renderer_.Render(in, &s)) {
    // 渲染失败**不许**静默返回：保留旧内容 + 明确报错（否则"黑窗"会被当成"本来就这样"）
    Log::Error(L"FolderWindow: Renderer 失败，本次不更新内容");
    return;
  }
  sumRenderMs_ += (anim_.Now() - tRender0);   // B7c：渲染段（只读诊断，见头文件说明）
  const double tSubmit0 = anim_.Now();

  const int w = s.w;
  const int h = s.h;
  // ---- 2026-10-31：记下"这一帧**真的上屏了**"的窗口尺寸与面板相对偏移（拖动跳过判据用）----
  //   ⚠ 位置有讲究：必须
  //     ① 在 `UpdateLayeredContent` 里（动画帧只走 TickAnimation，放重排处会让缓存落后）；
  //     ② 在**提交成功之后**（DComp 的 PresentContent / ULW 的 UpdateLayeredWindow 各自成功后）。
  //   曾经写在"渲染成功、提交之前"—— 那样一旦提交失败（DComp 设备丢失 / ULW 拒绝），
  //   缓存会记下一个**从未上屏**的几何，下一帧据此跳过重绘 ⇒ 画面永久停在旧内容。
  auto markDrawn = [&]() {
    const RECT vp = in.viewportOverride;
    const int m = ShadowMarginPx();
    drawnW_ = w;
    drawnH_ = h;
    if (vp.right > vp.left && vp.bottom > vp.top) {
      drawnRelL_ = layout_.panel.left - (vp.left + m);
      drawnRelT_ = layout_.panel.top - (vp.top + m);
    } else {
      drawnRelL_ = layout_.panel.left - layout_.widget.left;
      drawnRelT_ = layout_.panel.top - layout_.widget.top;
    }
    drawnValid_ = true;
  };

  // ---- G2（2026-10-23）：DComp 呈现路径（G1 可见性证明通过，D64 解封）----
  //   渲染器输出已是预乘 BGRA（与 ULW 同一份），直接进 DComp surface。
  //   失败退回下面的 ULW 路径（记日志，不静默 —— "黑窗不许被当成本来就这样"）。
  if (comp_ && comp_->ready() && !s.bgra.empty()) {
      if (!morphingNow) {
      void* fault = nullptr;
      const DWORD code = RenderGpuGlassFrameGuard(this, &fault);
      if (code != 0) {
        Log::Error(L"G4: GPU 玻璃渲染异常 code=" + std::to_wstring((unsigned long)code) +
                   L"（本帧起停用玻璃层，内容层不受影响）");
        gpuDisabled_ = true;   // SEH 捕获后停用玻璃层，避免每帧异常
      }
    }
    if (comp_->PresentContent(s.bgra.data(), w, h)) {
      markDrawn();          // 上屏成功才算"这一帧有效"（见 markDrawn 处注释）
      ++frames_;
      sumSubmitMs_ += (anim_.Now() - tSubmit0);
      return;
    }
    Log::Error(std::wstring(L"FolderWindow: DComp 呈现失败，本帧退回 ULW: ") +
               comp_->lastError());
  }

  // ---- B7c 热点③（2026-10-20）：按**尺寸**复用 DC + DIB section ----
  //   原先每帧 GetDC + CreateCompatibleDC + CreateDIBSection + 整幅 memcpy + 三个删除。
  //   实测这段合计只有 **0.33ms**（提交=字段），所以本条的收益上限就是那 0.33ms；
  //   做它是为了让"尺寸不变"的帧（静止重绘、翻页、生长动画里尺寸未变的帧）不再重建 GDI 对象。
  //   ⚠ 尺寸一变就重建（动画期逐帧变 ⇒ 这部分仍每帧重建，如实登记，不宣称收益）。
  //   ⚠ UpdateLayeredWindow 会在**返回前**读走 memDC 的内容，故 DIB 跨帧复用是安全的。
  if (dibW_ != w || dibH_ != h || !dibBmp_ || !dibDc_) {
    if (dibDc_ && dibOld_) { SelectObject(dibDc_, dibOld_); dibOld_ = nullptr; }
    if (dibBmp_) { DeleteObject(dibBmp_); dibBmp_ = nullptr; }
    if (dibDc_) { DeleteDC(dibDc_); dibDc_ = nullptr; }
    if (screenDc_) { ReleaseDC(hwnd_, screenDc_); screenDc_ = nullptr; }

    screenDc_ = GetDC(hwnd_);
    dibDc_ = CreateCompatibleDC(screenDc_);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dibBmp_ = CreateDIBSection(screenDc_, &bi, DIB_RGB_COLORS, &dibBits_, nullptr, 0);
    if (!dibBmp_ || !dibDc_) {
      Log::Error(L"FolderWindow: CreateDIBSection 失败 err=" + std::to_wstring(GetLastError()));
      if (dibBmp_) { DeleteObject(dibBmp_); dibBmp_ = nullptr; }
      if (dibDc_) { DeleteDC(dibDc_); dibDc_ = nullptr; }
      if (screenDc_) { ReleaseDC(hwnd_, screenDc_); screenDc_ = nullptr; }
      dibW_ = dibH_ = 0;
      return;
    }
    dibOld_ = SelectObject(dibDc_, dibBmp_);
    dibW_ = w;
    dibH_ = h;
  }
  HDC screen = screenDc_;
  HDC mem = dibDc_;
  void* bits = dibBits_;
  // 渲染器输出的已是 ULW 需要的预乘 alpha —— **整块拷入**（B1 的 GDI 画法不再使用）
  if (!s.bgra.empty() && bits) memcpy(bits, s.bgra.data(), s.bgra.size());

  POINT ptSrc{0, 0};
  SIZE sz{(LONG)w, (LONG)h};
  BLENDFUNCTION bf{};
  bf.BlendOp = AC_SRC_OVER;
  bf.SourceConstantAlpha = 255;
  bf.AlphaFormat = AC_SRC_ALPHA;

  // B1 复检教训（务必保留）：pptDst 必须传 **NULL** —— 非 NULL 时 UpdateLayeredWindow
  //   会连同位置一起设置，每次重绘都把窗口搬回 (0,0)（KI-055）。
  BOOL ok = UpdateLayeredWindow(hwnd_, screen, nullptr, &sz, mem, &ptSrc, 0, &bf, ULW_ALPHA);
  if (!ok) {
    Log::Error(std::wstring(L"FolderWindow: UpdateLayeredWindow 失败 err=") +
               std::to_wstring(GetLastError()));
  } else {
    markDrawn();          // 上屏成功才算"这一帧有效"（同 DComp 分支）
    ++frames_;
  }

  sumSubmitMs_ += (anim_.Now() - tSubmit0);   // B7c：提交段（只读诊断）
}

void FolderWindow::ReleaseSubmitResources() {
  // 顺序不能反：先把旧对象选回 DC，再删位图与 DC（否则位图仍被选中 ⇒ 删除失败/泄漏）。
  if (dibDc_ && dibOld_) { SelectObject(dibDc_, dibOld_); dibOld_ = nullptr; }
  if (dibBmp_) { DeleteObject(dibBmp_); dibBmp_ = nullptr; }
  if (dibDc_) { DeleteDC(dibDc_); dibDc_ = nullptr; }
  if (screenDc_ && hwnd_) { ReleaseDC(hwnd_, screenDc_); }
  screenDc_ = nullptr;
  dibBits_ = nullptr;
  dibW_ = dibH_ = 0;
}

void FolderWindow::ApplyDpiForWindow() {
  if (!hwnd_) return;
  const UINT dpiBefore = dpi_;
  dpi_ = mf::DpiForWindow(hwnd_);
  // ---- D77g（2026-10-27）：DPI 变了 ⇒ 背板必须作废 ----
  //   σ 是 "DIP × dpi/96" 的**像素半径**，烘焙进像素后就固定了；换屏（125%→150%）
  //   只重排布局不会重裁背板 ⇒ 模糊量还是旧屏的。这里清掉并补抓一次。
  if (dpiBefore != 0 && dpi_ != dpiBefore) {
    {
      std::lock_guard<std::mutex> lk(backdropMu_);
      backdropCur_.reset();
      backdropRect_ = RECT{};
      ++backdropSeq_;
    }
    lastRefreshMs_ = -1.0e9;
    lastShotRequestMs_ = -1.0e9;
  }
  // ---- B4j：DPI 变了 ⇒ 吸附格口必须**重查**（格口物理尺寸随 DPI/屏而变）----
  //   顺序刻意在 InvalidateDesktopGridCache 之后：先失效步长缓存，再查询才会真的打到 Shell。
  //   ⚠ 返回值是 fromShell，尺寸从 outPx 参数拿（与 Create 处同一教训）。
  {
    int pxQueried = 0;
    mf::InvalidateDesktopGridCache();
    collapsedFromShell_ = mf::QueryWidgetIconSizePx(dpi_, &pxQueried, &collapsedFromShell_);
    collapsedPx_ = pxQueried;
  }
  // ---- B4k：块（图形尺寸）同步重查（注册表缓存键含 dpi）----
  {
    int pxQueried = 0;
    blockFromRegistry_ = mf::QueryDesktopIconGraphicSizePx(dpi_, &pxQueried, &blockFromRegistry_);
    blockPx_ = pxQueried;
  }
  int px = collapsedPx_;   // 中间过渡尺寸用格口（Relayout 会按包围盒精调）

  // ---- B4i：DPI 变了 ⇒ ① 步长缓存必须失效（查询结果按 dpi 归一，换屏后不成立）；
  //                     ② 锚点要按新步长重新吸附（否则在新 DPI 下落在"旧格点"上）。
  //   为什么必须 Invalidate：DesktopGrid 的缓存键**含 dpi**，本可自洽；但显式失效更直白，
  //   且覆盖"用户改了桌面图标间距但 dpi 未变"这一情形（那种情况只能靠下次查询）。
  mf::InvalidateDesktopGridCache();
  if (hasLastPos_) {
    const RECT wk = mf::WorkAreaForPoint(lastPos_);
    lastPos_ = SnapThenClamp(lastPos_, px, wk);
  }

  RECT r = rect();
  selfMoving_ = true;   // DPI 变化引起的移动不是"用户放置"，不能写进锚点
  SetWindowPos(hwnd_, nullptr, r.left, r.top, px, px, SWP_NOZORDER | SWP_NOACTIVATE);
  selfMoving_ = false;
  // ⚠ 这里**不能**只调 BuildHitTable()：DPI 一变，锚点尺寸/工作区/面板尺寸全变，
  //   而 BuildHitTable() 只按**旧 layout_** 重填矩形 ⇒ 命中表与新 DPI 不一致
  //   （实测隐患：200% DPI 下命中表仍是 100% 的矩形，点哪都不中）。
  //   正确做法是整条重排链路 RelayoutAndRedraw()，它内部会重新 Compute 再 BuildHitTable。
  RelayoutAndRedraw();
}

// ---- B4i：吸附的可观测入口（仅供探针；实现与产品路径完全一致，见头文件注释）----
POINT FolderWindow::SnapForTest(POINT want) const {
  // B4j：与产品路径同一口径 —— 真实格口边长（不是回退常量）
  const int iconPx = CollapsedPx();
  const RECT work = mf::WorkAreaForPoint(want);
  mf::GridStep step{};
  mf::QueryDesktopIconSpacing(mf::SystemDpi(), &step);
  const POINT snapped = mf::LayoutEngine::SnapAnchorToGrid(want, iconPx, work, step.cx, step.cy);
  return ClampAnchorToWorkArea(snapped, iconPx, work);
}

void FolderWindow::GridStepForTest(int* cx, int* cy, bool* fromShell) const {
  mf::GridStep step{};
  const bool ok = mf::QueryDesktopIconSpacing(mf::SystemDpi(), &step);
  if (cx) *cx = step.cx;
  if (cy) *cy = step.cy;
  if (fromShell) *fromShell = ok;
}

// ---- D32：面板格边长（px，方形）—— 与产品**同一条**取值路径（TileStepPx），见头文件 KI-102 注释 ----
void FolderWindow::TileStepForTest(int* px) const {
  if (px) *px = TileStepPx();   // 0 = 未采用（引擎走回退），不是"格边长为 0"
}

// ---- KI-229（2026-10-27）：装一张合成背板（探针用，见头文件说明）----
void FolderWindow::SeedBackdropForTest() {
  RECT r = layout_.panel;
  if (!hwnd_ || r.right <= r.left || r.bottom <= r.top) return;
  InflateRect(&r, DipToPx(200, dpi_), DipToPx(200, dpi_));
  const int w = r.right - r.left;
  const int h = r.bottom - r.top;
  if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return;
  auto buf = std::make_shared<std::vector<uint8_t>>((size_t)w * (size_t)h * 4, (uint8_t)0);
  // 中灰不透明：既要让 `hasBg` 成立（GlassShader 读到像素才会走"有背板"分支），
  //   又要让明度自适应（暗抬亮/亮压暗）落在中间档，避免顺带改变观感判据。
  for (size_t i = 0; i + 3 < buf->size(); i += 4) {
    (*buf)[i + 0] = 0x80;
    (*buf)[i + 1] = 0x80;
    (*buf)[i + 2] = 0x80;
    (*buf)[i + 3] = 0xFF;
  }
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    backdropCur_ = std::move(buf);
    backdropRect_ = r;
    ++backdropSeq_;
  }
  // ⚠ 这两行是夹具的**必要条件**，别删：
  //   `MaybePrewarmBackdrop()` 的 `geomChanged` 只有在 `prewarmPanelRect_` 有效时才可能为真，
  //   而它只在"真的发过一次预热请求"后才被赋值。产品里拖动前必然预热过（日志有 321×321 请求），
  //   探针里没有（不注入抓帧服务 / 桌面快照线程也不发）。
  //   ⇒ 不补这两行，`geomChanged` 在探针里恒为 0，本用例会变成"永远绿"的假断言
  //     （实测：不加时把旧判据放回去也照样绿）。
  prewarmPanelRect_ = layout_.panel;   // 假装"刚预热完，面板就在此处"
  prewarmTried_ = true;
  backdropDrops_ = 0;
  backdropMissFrames_ = 0;
  hadBackdropLastFrame_ = false;
  Log::Info(L"KI-229 探针：装入合成背板 " + std::to_wstring(w) + L"x" + std::to_wstring(h));
}

void FolderWindow::SavePosition(FolderConfig* folder) const {
  if (!folder) return;
  POINT pos{};
  bool have = false;
  if (hasLastPos_) {
    pos = lastPos_;
    have = true;
  } else if (hwnd_) {
    RECT r = rect();
    if (r.left != 0 || r.top != 0) {
      pos = POINT{r.left, r.top};
      have = true;
    }
  }
  if (!have) return;

  folder->lastMonitor = mf::MonitorDeviceName(hwnd_ ? hwnd_ : GetDesktopWindow());
  bool found = false;
  for (auto& [mon, p] : folder->positions) {
    if (mon == folder->lastMonitor) {
      p = Position{pos.x, pos.y};
      found = true;
      break;
    }
  }
  if (!found) {
    folder->positions.emplace_back(folder->lastMonitor, Position{pos.x, pos.y});
  }
}

void FolderWindow::RestorePosition(const FolderConfig& folder) {
  if (!hwnd_) return;
  auto it = folder.positions.end();
  for (auto i = folder.positions.begin(); i != folder.positions.end(); ++i) {
    if (i->first == folder.lastMonitor) { it = i; break; }
  }
  if (it == folder.positions.end() && !folder.positions.empty()) {
    it = folder.positions.begin();
  }
  if (it == folder.positions.end()) return;

  // B4j：吸附步长按真实格口边长（与 Create/拖动同一口径）
  const int px = CollapsedPx();
  POINT want{it->second.x, it->second.y};
  const RECT work = mf::WorkAreaForPoint(want);
  // 与拖动/Create 共用同一个夹取函数（"屏幕边界概念"只有一处实现）
  // B4i（决策 D-d）：**载入时吸附一次** —— 老位置不在格点上时消除割裂感；
  //   落盘随下次正常保存发生（不在这里额外写盘）。
  const POINT c = SnapThenClamp(want, px, work);
  // 只设位置并**同步锚点**：否则 RelayoutAndRedraw 仍按旧锚点布局（窗口会被搬回去）
  lastPos_ = c;
  hasLastPos_ = true;
  SetWindowPos(hwnd_, nullptr, c.x, c.y, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
  RelayoutAndRedraw();
}

void FolderWindow::MoveTo(int x, int y) {
  if (!hwnd_) return;
  // 2026-11-01：复用 `RestorePosition` 那条"屏幕边界概念"的**唯一实现**（SnapThenClamp），
  //   不再在调用方另算一遍夹取 —— 两处各算一遍必然分叉（KI-102 同族）。
  const int px = CollapsedPx();
  const RECT work = mf::WorkAreaForPoint(POINT{x, y});
  const POINT c = SnapThenClamp(POINT{x, y}, px, work);
  lastPos_ = c;
  hasLastPos_ = true;
  SetWindowPos(hwnd_, nullptr, c.x, c.y, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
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
      // 保留兼容分支：常驻路径下消息循环会再画一次（幂等）
      PostMessageW(hwnd_, WM_APP + 10, 0, 0);
      return 0;

    case WM_APP + 10:
      // B5：取走后台复制的完成结果（只写队列的 worker → 只在这里定稿，见 FolderWindowB5.cpp 纪律②）
      PumpDropCompletions();
      RelayoutAndRedraw();
      return 0;

    case kBackdropMsg: {
      // D77b：工作线程只置了"有结果"，这里在 UI 线程取走并落进背板缓存，
      //   再重画（跨线程不碰 D2D/窗口，与 B7a-2 同一口径）。
      TakeBackdropIfReady();
      // B7a-2：抓帧线程只放了缓冲，这里在 UI 线程重画（不跨线程碰 D2D/窗口）
      UpdateLayeredContent(anim_.running() ? anim_.progress() : 1.0);
      if (prewarmOnly_) {
        // 预热只取首帧：若此刻没有展开/动画则退订；若展开已开始，则把它转为正常订阅
        //   （否则动画期间丢掉后续帧，背板会停在预热那一帧）。
        prewarmOnly_ = false;
        if (!expanded_ && !anim_.running()) StopBackdropCapture();
      }
      return 0;
    }

    // ---- B5：条目右键菜单（F2 / D16 冻结清单）----
    //   收起态图标右键 = 同款菜单（FD-17）：此时 cell<0，菜单里只有对"整个文件夹"有意义的项
    //   会生效（移除引用/重命名针对条目，条目下标非法时会明确返回 false，不静默）。
    case WM_RBUTTONUP: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ClientToScreen(hwnd_, &pt);
      int cell = -1;
      const MenuKind kind = MenuKindForPoint(pt, &cell);
      if (kind == MenuKind::Panel) {
        // 展开态空白 / 收起态图标块 → 面板菜单（设计-v6 §3 / UI-v8 §5）
        const int id = ShowPanelMenu();
        if (id != kPanelMenuNone) InvokePanelMenuItem(id);
        return 0;
      }
      if (kind == MenuKind::Item) {
        const int id = ShowItemMenu(cell);
        if (id != kMenuNone) InvokeMenuItem(cell, id);
      }
      return 0;
    }
    case WM_WINDOWPOSCHANGED: {
      auto* wpos = reinterpret_cast<WINDOWPOS*>(lp);
      // ⚠ 只在**不是引擎自己重排**时更新锚点：引擎会把窗口移到并集包围盒原点，
      //   那不是"用户放置的位置"；无条件记录会让锚点在向上翻转时偏"面板高+间隙"（实测 430px）。
      if (wpos && !(wpos->flags & SWP_NOMOVE) && !selfMoving_) {
        lastPos_.x = wpos->x;
        lastPos_.y = wpos->y;
        hasLastPos_ = true;
      }
      return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    case WM_DPICHANGED: {
      // X-02（2026-12-21）：只走 ApplyDpiForWindow 这一条重排链。
      //   它内部已经：按新 DPI 重查格口/块尺寸 → SnapThenClamp(锚点) → selfMoving_ 守卫下
      //   SetWindowPos → RelayoutAndRedraw。旧代码在这之后再按系统 suggested 矩形移动窗口：
      //   那次 SetWindowPos 没有 selfMoving_ 守卫 ⇒ 同步派发的 WM_WINDOWPOSCHANGED 会把
      //   suggested.left/top（窗口外框左上角，含投影边距）写成 lastPos_，锚点被污染；
      //   随后 Relayout 又以它布局 ⇒ 窗口漂移（合成消息实测锚点被改写成 suggested 原点）。
      //   suggested 只是系统对**窗口外框**的建议矩形，不是本挂件的锚点，这里不再使用它。
      ApplyDpiForWindow();
      return 0;
    }

    case WM_PAINT: {
      // ---- D54：按**当前**进度重绘，而不是恒按终态 1.0 ----
      //   为什么必须改（否则"平滑"随时可能被一帧终态画面打断）：D54 的自走循环在帧间泵消息，
      //   而 `SetWindowPos` 会（依系统而定）使窗口失效 ⇒ 消息队列空闲时派发 WM_PAINT。
      //   旧写法恒用 `1.0` ⇒ 动画中途一旦收到 WM_PAINT，就把**终态**画面画进**中间态**的窗口矩形
      //   —— 一帧错位闪动，正是"每一帧都要平滑"要消灭的东西。
      //   （这不是 D54 新引入的：旧代码同样恒用 1.0，只是旧节拍下更难撞上。）
      //   静止时 `anim_.running()` 为假 ⇒ 仍是 1.0，与旧行为逐字节一致。
      // ---- 2026-11-03（KI-288）**契约再改一层**：动画期干脆不出图 ----
      //   用户上报"打开动画强烈抖动"，逐层追下去发现根因是**每帧渲染两遍**：
      //   本分支在动画期调 `UpdateLayeredContent`，而自走循环的 Tick 刚刚提交过同一帧内容
      //   （progress 只在 `Advance()` 里变，两次调用拿到的是同一个值）⇒ 纯浪费一次
      //   整帧渲染 + 一次 ULW 提交；且它紧跟在 `DwmFlush()` 之后、下一次采样之前 ⇒
      //   采样相位被推后 ⇒ 提交错过合成边界 ⇒ 该帧显示两个周期（= 抖动）。
      //   ⇒ 动画期只 `ValidateRect`（下面的分支）。KI-179 的旧断言"必须按当前进度重绘"
      //     恰好把这个缺陷固化成了契约，已随之改写为"动画期重绘次数 = 0"（见 --test-widget）。
      // ---- KI-179（D56 · D55 复检整改）：把"本处真正用于重绘的进度"记下来供探针断言 ----
      //   为什么必须**同一个变量**既传下去又记账（照 KI-102 的纪律）：若记账另算一份，
      //   那么"这里改回恒 1.0"的回归**不会改变记账值** ⇒ 断言变成假绿。实测双向证明见
      //   tools/recheck/d56-gate-proof.ps1（破坏 = 把 paintProgress 改成 1.0 ⇒ 指定断言报红）。
      //   ⚠ D55 复检当时这条修复**没有任何断言**（门禁 0 的反向破坏下三支全绿，见 KI-179）。
      const bool wasRunning = anim_.running();
      const double paintProgress = wasRunning ? anim_.progress() : 1.0;
      ++paintHandled_;
      lastPaintProgress_ = paintProgress;
      // ---- D57：**锁存**"动画仍在跑时收到的 WM_PAINT"的进度 ----
      //   为什么必须锁存（本轮实测的夹具失配）：D57 把点火从 `SetTimer` 换成自投消息之后，
      //   帧循环可能在**一次** `DispatchMessage` 里就跑完整段动画 ⇒ 夹具"派发返回后立刻看
      //   `animating()`"永远已经是 false，读不到中途值（实测 KI-179 由绿转红：
      //   "动画期间读到=0、WM_PAINT 处理次数=1"）。
      //   锁存点放在**处理的那一刻**（同一变量既用于重绘又用于记账，KI-102 纪律），
      //   于是判据不再依赖"派发粒度"；而动画结束后系统补发的那次 `wasRunning=false`，
      //   不会污染这里的值（这正是原注释担心的"读晚了会假红"）。
      if (wasRunning) {
        paintDuringAnim_ = true;
        paintProgressDuringAnim_ = paintProgress;
        ++paintDuringAnimCount_;
        // ---- 2026-11-03（KI-288）：动画期 **不重绘**，只把窗口标为有效 ----
        //   这一条是"打开动画强烈抖动"的主修：原来的 `UpdateLayeredContent(paintProgress)`
        //   每帧把整幅画面**再渲染一遍 + 再提交一遍**（内容与 Tick 刚提交的那帧逐值相同），
        //   而且发生在 `DwmFlush()` 之后、下一次采样之前 ⇒ 采样相位被推走 ⇒ 该帧多显示一个
        //   刷新周期（锯齿式顿挫）。分层窗（ULW）与 DComp 窗的画面都来自我们主动提交的位图，
        //   WM_PAINT 不承担任何出图职责 ⇒ 动画期跳过是**语义正确**的，不只是省时间。
        //   ⚠ 不要把它改成"按当前进度重绘"—— 那正是这里原来做的事，也是抖动来源。
        ++paintSkippedDuringAnim_;
        ValidateRect(hwnd_, nullptr);
        return 0;
      }
      UpdateLayeredContent(paintProgress);
      ValidateRect(hwnd_, nullptr);
      return 0;
    }

    // ---- D57：点火消息（自投；替代"等首个 WM_TIMER"）----
    //   走到这里时 `SetExpanded` / `SetPage` 已经 Start 完并画过 p=0 那一帧，
    //   距 Start 通常 <1ms ⇒ 首帧不再跳过一段进度（细节见常量区的 D57 注释）。
    //   计数与 WM_TIMER 共用同一个 `timerWakeDrives_`：正常路径下每次动画恰好 1 次
    //   （进入循环即摘表，定时器来不及到期）；若节拍退回定时器，该计数会涨到 20+，
    //   D54 那条"≤2"的确定性判据因此**仍然有效**（没有变成永不失败的夹具）。
    case kAnimKickMsg:
      RunAnimationFrameLoop();   // 计数在循环入口（见 RunAnimationFrameLoop 的 D57 说明）
      return 0;

    case WM_TIMER:
      // 动画帧驱动（设计 §7.8：SetTimer 只在动画期间存在 —— 结束时就 KillTimer）
      // B7b-3（F7）：2s 轮询运行中状态（只展开时挂；收起时已在 StopProcessPolling 里摘掉）
      if (wp == kPrewarmTimerId) {
        KillTimer(hwnd_, kPrewarmTimerId);
        MaybePrewarmBackdrop();     // D77e：延后到此刻再预热
        return 0;
      }
      if (wp == kProcessPollTimerId) {
        RefreshRunningNow();
        RefreshBackdropWhenIdle();   // D77b：顺带做陈旧背板刷新（内部自带 4s 节流）
        return 0;
      }
      if (wp == kAnimTimerId) {
        // ---- D54（2026-10-16 用户：「让它每一帧都能平滑过渡」）：节拍改由 vsync 给，定时器只当"点火器" ----
        //   ⚠⚠ 前四代做法的取舍全部留痕在此（结论在最后；前几代只留否定数据，避免再走一遍）：
        //     ① 2026-10-15（B7c）"按 kFrameDueMs 补上已到期的帧"（catch-up 循环）：
        //        实测 frames **11 → 11.2**，**无收益**，已删。否定数据：`平均帧耗时=9.6ms`
        //        而 `平均间隔=26.6ms` —— 每帧只花 ~10ms 却要等 ~17ms 才等到下一次 WM_TIMER
        //        ⇒ 瓶颈是**唤醒节拍**，不是单帧计算量；catch-up 的到期判据（≥16.7ms）
        //        在"干活比节拍快"时**永不成立**，等于没改。
        //     ② 2026-10-15 第二轮 "一次唤醒连推 N 帧（按**帧数**）"：锁帧时代有效，
        //        取消锁帧后第二次 Advance 只隔几微秒 ⇒ `dt≈0` ⇒ **第二帧根本没画**
        //        （实测帧间隔恒 16.7ms = 60fps，单帧 9.3ms、空等 7.4ms）。
        //     ③ **D45（已被 D54 取代）**：按**时间预算**循环（`kWakeBudgetMs = 15ms`，已删）。
        //        它让每次唤醒出 2 帧，但**节拍仍由 WM_TIMER 给**。实测（本轮从产品日志取真实值，
        //        D53b 版）：收起 35~38 帧 / 平均间隔 **9.8~10.4ms** / 单帧工作仅 **2.0~2.3ms**
        //        / 等 vsync 5.7~6.4ms / 最大间隔 **31.2~36.6ms**；本机刷新率实测 **120Hz
        //        （8.33ms）** ⇒ 发帧与刷新**系统性差拍**：每 ~5 帧多攒一个刷新周期
        //        ⇒ 每 ~5 帧就有一帧被显示两个周期（另一帧被覆盖，从未被人眼看到）＝用户看到的"一顿"。
        //        D52 已证明这不是"一次唤醒推几帧"能修的：三种循环写法的 dprog 摆幅同量级。
        //     ④ **D54（现行）**：`RunAnimationFrameLoop()` —— 定时器只负责把循环点着，
        //        之后**自走**：每帧末尾的 `DwmFlush()` 就是 vsync 节拍源，一刷新一帧。
        //        逐帧工作只占 2~2.5ms ≪ 8.33ms ⇒ 刷新预算内可达。**不动**系统定时器分辨率
        //        （不用 timeBeginPeriod），动画结束即 KillTimer。
        //   ⚠ 下面这行计数是"节拍由定时器给了几次"的**唯一**观测点：自走循环下每次动画只经过
        //     这里 **1** 次（进入循环即摘表）；旧节拍下每次唤醒都经过 ⇒ **20+**。探针据此有一条
        //     **确定性**判据（与机器负载无关），与统计性的抖动率互补 —— 理由见
        //     `timerWakeDrivesForTest()` 的说明（安静机器上旧节拍的抖动有时测不出来）。
        //   ⚠ 计数已移到 `RunAnimationFrameLoop` 入口（D57）：本处若也 ++，那么"队列里残留的
        //     过期点火消息"会被算进来（实测 3 次/段），计数就不再等于"这段动画被点着几次"。
        //     口径改为**真正进入循环**的次数后：正常路径恒 1；旧节拍（每次唤醒进一次循环、
        //     每次只推一两帧）仍会 20+ ⇒ D54 那条"≤2"的确定性判据依然有效。
        RunAnimationFrameLoop();
        return 0;
      }
      if (wp == kGlassTimerId) {
        // 折射强度滑块的去抖定时器：只负责重订阅，不参与动画节拍。
        KillTimer(hwnd_, kGlassTimerId);
        RestartBackdropForGlass();
        return 0;
      }
      // ---- B7b-3b/3c（2026-10-28）：气泡的两个一次性定时器 ----
      if (wp == kNameTipTimerId) {
        FireNameTip();                 // 内部会先 KillTimer（一次性）
        return 0;
      }
      if (wp == kBubbleHideTimerId) {
        KillTimer(hwnd_, kBubbleHideTimerId);
        toastActive_ = false;
        if (bubble_) bubble_->Hide();
        return 0;
      }
      break;

    case WM_KEYDOWN:
      OnKeyDown(wp);
      return 0;

    // ---- 面板外点击收起（设计-v4 §7.6）----
    // 主路径 = SetCapture：展开时 PrepareForInteraction() 激活窗口，激活被拒则用捕获兜底；
    //   两种情形下"点到窗外"都会走到 WM_CAPTURECHANGED（见下），那条路**不依赖激活状态**。
    // 下面两条（WM_ACTIVATE/WM_KILLFOCUS）是**契约第 2 条路的补充**，不是主路径：
    //   ⚠ 2026-10-14 修正：初版**只**靠这两条，结果用户实测"展开后点别处不收起"。
    //     日志铁证：挂件是 WS_EX_NOACTIVATE，点图标展开那一刻窗口并未被激活，
    //     而"摘掉 NOACTIVATE 样式"并不等于"变成激活态" ⇒ WA_INACTIVE 不产生。
    //     试用期间 10 次收起**每次前面都有一次面板内点击**（那才真正激活），
    //     且"失去键盘焦点"为 0 次、键盘日志为 0 条（键盘同样因此全程失效）。
    //   现在 PrepareForInteraction() 会真正激活，所以这两条才真正可用。
    // ⚠ 只在**展开态**收起：收起态挂件常驻桌面且带 WS_EX_NOACTIVATE 不抢焦点，
    //   在那里收开会把"点一下别的窗口就消失"这种荒谬行为装进去。
    case WM_ACTIVATE:
      // ---- 2026-10-15 P0 修复（用户上报"展开后小窗口立刻消失"）----
      // 症状（%APPDATA%\MacFolder\MacFolder-20261015.log 实证）：
      //   15:02:35.640 单击图标块 → 切换展开态 / 展开获取交互 → 激活=成功
      //   15:02:36.367 面板外点击（失去激活）→ 收起        ← 727ms 后，用户**没点任何地方**
      // 同型在 15:02:31 也发生（展开 → 0.4s 后收起）。表现就是"面板闪一下就没了"。
      //
      // 根因：**「失去激活」不是「用户点了别处」的可靠信号。**
      //   本窗口是 WS_EX_NOACTIVATE 的桌面常驻挂件，展开时才临时摘掉该样式并
      //   SetForegroundWindow 申请前台。用户的那次点击落在**桌面**上，我们并非
      //   由真实用户输入合法取得前台 ⇒ 系统会在随后的消息回合里**回滚**这次前台变更，
      //   送来一个 WA_INACTIVE。它表达的是"我们没被真正激活"，而**不是**"用户点了窗外"。
      //   本机另有动态壁纸/桌面工具（NeXuS/NxDock）也会周期性抢前台，同型误判同样成立。
      //
      // 修法：展开态的"点击窗外收起"**只**认 SetCapture 那条路（WM_CAPTURECHANGED，
      //   见下方分支）—— 它由真实的下一击产生，不依赖激活状态，因此不会误触发。
      //   WA_INACTIVE 仅记录、**不再收起**（保留日志便于日后排障与回归观察）。
      if (LOWORD(wp) == WA_INACTIVE && expanded_) {
        HWND fg = GetForegroundWindow();
        wchar_t cls[128]{};
        if (fg) GetClassNameW(fg, cls, 127);
        DWORD pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &pid);
        Log::Info(std::wstring(L"FolderWindow: 收到 WA_INACTIVE（**不收起**，仅记录）[新前台 cls=") +
                  (cls[0] ? cls : L"(无)") + L" pid=" + std::to_wstring(pid) + L" 我们pid=" +
                  std::to_wstring((long long)GetCurrentProcessId()) + L" 持有捕获=" +
                  (captureHeld_ ? L"1" : L"0") + L"]");
      }
      return 0;

    case WM_KILLFOCUS:
      // 同上：焦点丢失同样不是"用户点了窗外"的证据（它还会被系统自身的前台回滚触发）。
      //   键盘输入的正确前提是**持有焦点**，但这属于"键盘是否可用"的问题，
      //   不应该用"收起面板"来应答 —— 否则一次无关的焦点抖动就会关掉用户正在看的面板。
      if (expanded_) {
        Log::Info(L"FolderWindow: 收到 WM_KILLFOCUS（**不收起**，仅记录）");
      }
      return 0;

    case WM_CANCELMODE:
      // 系统菜单 / 模态循环打断（Alt-Tab、任务栏预览等）：与 WM_CAPTURECHANGED 同族兜底
      if (drag_.active) {
        drag_.active = false;
        drag_.moved = false;
        Log::Info(L"FolderWindow: WM_CANCELMODE → 取消拖动");
      }
      // B5：内部排序同样要退出（否则插入线会一直亮着，下一次按下从旧位置开始）
      if (idrag_.active) CancelInternalDrag();
      // X-03（2026-12-21）：取消拖动后必须走**唯一的捕获收敛点** SyncCapture()。
      //   旧实现只清 drag_：captureHeld_ 仍为 true、系统捕获仍在窗口上；而 WM_LBUTTONUP 的
      //   拖动分支因 drag_.active==false 不再进入，也就没有机会 SyncCapture ⇒ 鼠标被已取消的
      //   拖动长期占住（合成 WM_CANCELMODE 实测：取消后 GetCapture()==hwnd、captureHeld=1）。
      //   SyncCapture 按 drag_.active || captureFallback_ 判断：收起态拖动取消后真正释放；
      //   展开态仍需要的捕获兜底保持不动。
      if (hwnd_) SyncCapture();
      return 0;

    case WM_ERASEBKGND:
      return 1;

    case WM_NCHITTEST:
      return HTCLIENT;

    case WM_MOUSEWHEEL: {
      // ---- KI-233（2026-10-27，用户上报「鼠标交互不灵敏」）：纵向滚轮 = 翻页 ----
      //   设计-v6 §3「满员」行把翻页交互定为「① 滚轮（纵向滚轮 = 翻页）② 单击底部圆点
      //   ③ PageUp/PageDown 或 ←/→」。修前 WndProc **根本没有 WM_MOUSEWHEEL 分支**
      //   （直接落到 DefWindowProc）⇒ 在面板上滚轮毫无反应，翻页只剩键盘。
      //   闸门与键盘 OnKeyDown 同口径：生长/收缩期间不翻页（SetPage 会把生长**直接落定**，
      //   用户看到的是"抽一下"）。只按**方向**翻，不看幅度 —— 高精度/电容滚轮的单次 delta
      //   可能远小于 WHEEL_DELTA，按幅度判会"滚了没反应"。
      if (!expanded_) return 0;
      if (anim_.running() &&
          (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
        return 0;
      }
      const int delta = GET_WHEEL_DELTA_WPARAM(wp);
      if (delta > 0) {
        if (SetPage(currentPage_ - 1)) Log::Info(L"FolderWindow: 滚轮 → 上一页");
      } else if (delta < 0) {
        if (SetPage(currentPage_ + 1)) Log::Info(L"FolderWindow: 滚轮 → 下一页");
      }
      return 0;
    }

    case WM_LBUTTONDOWN: {
      // B4 停等点补充：**挂件本体可拖动**（此前恒 HTCLIENT + 无鼠标移动处理 = 完全动不了，
      //   实测用户试用时当场发现）。设计 §7.6 允许"SetCapture 或 WM_ACTIVATE 两条路之一"，
      //   这里用 SetCapture（不注册全局钩子，附录 C 第 1 条）。
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ClientToScreen(hwnd_, &pt);
      int cell = -1;
      const HitPart part = HitTestPart(pt, &cell);
      // 拖动只从"图标块"发起：面板里的点击仍归条目/面板语义（条目拖放是 B5 的 OLE，两套机制不混）
      if (part == HitPart::IconTile) {
        drag_.active = true;
        drag_.moved = false;
        drag_.startScreen = pt;
        // X-01（2026-12-21）：位移基准必须是**锚点 lastPos_**，不能取 rect() 左上角。
        //   收起态窗口 = 内容包围盒 + 外投影边距（产品开 10 DIP），而内容包围盒（正方形）
        //   本身又与锚点格口有偏移；实测 120dpi 下窗口左上角 = 锚点 + (-13,-10)。
        //   旧写法把"窗口左上角 + 鼠标位移"直接写回 lastPos_ ⇒ 起步先跳 (-13,-10)，
        //   整段拖动都带着常量偏差（DragBy 探针用锚点，所以既有门禁没抓到）。
        drag_.startWin = hasLastPos_ ? lastPos_ : POINT{rect().left, rect().top};
        // ---- 2026-10-31：阈值不再只看系统 SM_CXDRAG/SM_CYDRAG（本机 4px）----
        //   4px 对"想点一下"的人来说太窄：按下时的轻微手抖就会把它变成"拖动候选"，
        //   抬起时 `moved=true` ⇒ 走"拖动结束"分支 ⇒ **这一次点击被吞掉**，
        //   用户只能再点一次（正是"需要重复点击"的来源之一）。
        //   抬到 6 DIP（120dpi ≈ 7px）后，手抖仍算点击，而真正的拖拽（通常几十像素）
        //   不受影响 —— 拖动启动的判据仍是"位移超过阈值"，只是阈值更宽容。
        const int sysDrag = (std::max)((int)GetSystemMetrics(SM_CXDRAG),
                                       (int)GetSystemMetrics(SM_CYDRAG));
        const int dipDrag = DipToPx(6, dpi_);
        drag_.threshold = (std::max)(sysDrag, dipDrag);
        // KI-229：记下拖动起点的背板计数 —— 松手时打印增量，用来人工复核"拖动有没有让玻璃闪"
        dragStatDrops0_ = backdropDrops_;
        dragStatMiss0_ = backdropMissFrames_;
        SyncCapture();
        Log::Info(L"FolderWindow: 按下图标块 → 进入拖动候选（阈值 " +
                  std::to_wstring(drag_.threshold) + L"px）");
      } else if (part == HitPart::Cell) {
        focusedCell_ = cell;
        lastActivated_ = cell;
        // B7b-2：按压反馈（按下期间该格画 pressFill；松手/取消由 ClearHoverAndPress 清）
        pressIndex_ = cell;
        hoverIndex_ = cell;
        // ---- B5：条目格按下 = 内部排序的拖动候选（设计-v6 §7.9：不走 OLE，更跟手）----
        //   为什么不用图标块那条 drag_：那条是"搬窗口"，语义完全不同，共用会把两件事混起来。
        BeginInternalDrag(cell);
        RelayoutAndRedraw();   // 让"按下"这一帧就亮起来（ULW 没有局部失效）
        Log::Info(L"FolderWindow: 单击条目格 #" + std::to_wstring(cell) + L"（启动归 B5 键盘路径）");
      } else if (part == HitPart::Panel) {
        // 面板空白处单击 —— 设计-v4 §3 未定义动作，保持"不收起"（避免误触收起）。
        //
        // ---- 2026-10-31（用户：「点击后立即触发，不要点两次」）：生长期/收缩期**再点块 = 反向** ----
        //   修前这两段动画里点击面板是**完全静默**的：`HitTestPart` 的动画分支只区分
        //   "玻璃内 / 玻璃外"，内部一律返回 Panel，而 Panel 在静止态语义是"空白无动作"。
        //   用户看到的是"我点了，什么都没发生"，于是再点一次 —— 而第二次往往落在面板外
        //   （已经被吓得点远一点）才收起。这就是"必须点两次"的实感。
        //
        //   现在的语义（只在动画期生效，静止态仍是 KI-187 的"内部任何地方都不收起"）：
        //     · 点落在**块**（`collapsedIconRect`，即当初点的那个图标）⇒ 立刻反向，
        //       展开中 ⇒ 收起、收起中 ⇒ 再展开（Animator 的"反向接续"已支持从当前进度起算）；
        //     · 双击的第二击（距上一次切换 ≤350ms）**吞掉** —— 否则"双击图标"会变成
        //       "展开又收起"（用户会以为界面在抽搐）。
        if (anim_.running() &&
            (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
          RECT blk = layout_.collapsedIconRect;
          if (blk.right > blk.left && blk.bottom > blk.top) {
            InflateRect(&blk, DipToPx(6, dpi_), DipToPx(6, dpi_));
            if (PtInRect(&blk, pt)) {
              const unsigned long long now = GetTickCount64();
              const bool doubleTap = (lastToggleTick_ != 0) && (now - lastToggleTick_ <= 350);
              lastToggleTick_ = now;
              if (doubleTap) {
                Log::Info(L"2026-10-31: 动画期块上连击第二击 → 吞掉（不反向、不启动）");
              } else {
                Log::Info(std::wstring(L"2026-10-31: 动画期点块 → 立即反向为 ") +
                          (expanded_ ? L"收起" : L"展开") + L"（进度 " +
                          std::to_wstring((int)(anim_.progress() * 100)) + L"%）");
                ToggleExpand();
              }
              return 0;
            }
          }
        }
        // ---- 2026-10-28（KI-231①）：生长动画期这一分支还会接住**条目格**上的点击 ----
        //   原因：动画期 `HitTestPart` 只认 Panel（KI-194，避免点到窗口外的格子），
        //   于是展开那 500ms 里点条目什么都不会发生 —— 用户感知是"点了没反应"。
        //   这里按**终态面板几何**（`layout_.cells`，布局是在 Start 之前就排好的）解出格子，
        //   记下来等动画落定那一帧再启动（兑现点在 `TickAnimation` 的 justFinished 分支）。
        //   ⚠ 只在 `ShouldQueueClickDuringGrow` 为真时排队；静止态的 Panel 仍是"空白无动作"。
        pendingLaunchCell_ = -1;
        if (ShouldQueueClickDuringGrow(expanded_, anim_.running(), anim_.kind(), anim_.progress())) {
          const int idx = LayoutEngine::CellIndexAtPoint(layout_, pt, (int)renderItems_.size());
          if (idx >= 0) {
            pendingLaunchCell_ = idx;
            pendingLaunchAdmin_ = (GetKeyState(VK_SHIFT) < 0);
            Log::Info(L"KI-231①: 生长动画期点击 → 排队格 #" + std::to_wstring(idx) +
                      L"（进度 " + std::to_wstring((int)(anim_.progress() * 100)) +
                      L"%，待动画落定后启动）");
          }
        }
        if (pendingLaunchCell_ < 0) {
          Log::Info(L"FolderWindow: 单击面板空白（无动作）");
        }
      } else {
        // ---- 2026-10-15 回归修复（用户上报「又出现了以前点击其他地方无法收起的 bug」）----
        // part == HitPart::None ⇒ 这一击落在**挂件几何之外**。
        //
        // 为什么必须有这条分支：展开态我们**无条件持有鼠标捕获**（KI-106 的修法），
        //   于是"点窗外"的那一击会**先送到我们这里**（WM_LBUTTONDOWN，坐标为窗外），
        //   而不是交给别的窗口再回送 WM_CAPTURECHANGED。旧代码只认 WM_CAPTURECHANGED，
        //   又没有 None 分支 ⇒ 这一击被**静默吞掉**，面板收不起来。
        //   （这正是"以前那个 bug"复现的机制：不是旧逻辑退化了，而是捕获路径改变了
        //     一击的投递对象，而"窗外一击"这一侧从来没写。）
        //
        // 语义：展开态点到窗外 ⇒ 收起（与 WM_CAPTURECHANGED 那条路**同一语义**，
        //   两条路互补：收到一击时走这里；捕获被夺走时走那里）。
        //
        // ---- KI-187（2026-10-18 用户两次纠正后的**最终口径**）----
        // 「展开后的**内部任何地方**点击都不能收起，只有点击**外部**才会收起。」
        //   内部 = 整个面板矩形（圆角不参与，四角也算内部）；外部 = 面板矩形之外。
        //   走到这个分支的一定是外部点（内部点会先命中 Cell / Panel 并 return），
        //   所以这里**无条件收起**，不再做"圆角外 / 窗内留白"之类的细分。
        if (expanded_) {
          Log::Info(std::wstring(L"FolderWindow: 面板外部点击 → 收起 [pt=(") +
                    std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) + L")]");
          SetExpanded(false);
        }
      }
      return 0;
    }

    case WM_MOUSELEAVE:
      // B7b-2：鼠标离开窗口 ⇒ 悬停高光必须消失（没有这条，高光会粘在最后一个格子上）
      trackingLeave_ = false;
      if (!drag_.active && !idrag_.active && hoverIndex_ >= 0) {
        hoverIndex_ = -1;
        RelayoutAndRedraw();
      }
      return 0;

    case WM_MOUSEMOVE: {
      // ---- B5：内部排序期间只更新插入位，不动窗口位置 ----
      if (idrag_.active) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd_, &pt);
        UpdateInternalDrag(pt);
        return 0;
      }
      if (!drag_.active) {
        // B7b-2：非拖动态 ⇒ 更新悬停高光，然后照原样交给 DefWindowProc
        UpdateHover(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        break;
      }
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ClientToScreen(hwnd_, &pt);
      const int dx = pt.x - drag_.startScreen.x;
      const int dy = pt.y - drag_.startScreen.y;
      if (!drag_.moved) {
        if (std::abs(dx) <= drag_.threshold && std::abs(dy) <= drag_.threshold) return 0;   // 还没过阈值
        drag_.moved = true;
        Log::Info(L"FolderWindow: 超过阈值 → 进入拖动");
      }
      // 目标位置 = 起点 + 位移；**先夹进工作区**（图标必须完整可见），
      //   再交给 RelayoutAndRedraw() 走 LayoutEngine 避让（面板不越界、必要时翻转方向）
      // ⚠ B4i 决策 D-b：拖动中**保持自由跟手，不吸附**（与 Explorer 手感一致，且避免抖动）。
      //   吸附只发生在松手时（见 WM_LBUTTONUP）—— 所以这里仍用 Clamp，**不是** SnapThenClamp。
      // B4j：夹取边界按真实格口边长（CollapsedPx）。
      const int iconPx = CollapsedPx();
      const RECT work = mf::WorkAreaForPoint(POINT{drag_.startWin.x + dx, drag_.startWin.y + dy});
      POINT want{drag_.startWin.x + dx, drag_.startWin.y + dy};
      const POINT tgt = ClampAnchorToWorkArea(want, iconPx, work);
      if (tgt.x != lastPos_.x || tgt.y != lastPos_.y || !hasLastPos_) {
        lastPos_ = tgt;
        hasLastPos_ = true;
        // 2026-10-31：拖动期允许"只移窗口不重绘"（判据见 RelayoutAndRedraw 的注释）
        RelayoutAndRedraw(true);
        FollowBackdrop();         // D70：玻璃内容跟着拖动走
      }
      return 0;
    }

    case WM_LBUTTONUP: {
      // B7b-2：松手即撤按压反馈（先撤再走各条语义，避免"提交排序"那条路径提前 return）
      if (pressIndex_ >= 0) {
        pressIndex_ = -1;
        RelayoutAndRedraw();
      }
      // ---- 2026-10-28（KI-231①）：动画期排队的点击 —— 松手点必须仍落在同一格 ----
      //   （用户按下后拖到别处再松手不算点击，与非动画期的 KI-232 口径一致）
      if (pendingLaunchCell_ >= 0) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd_, &pt);
        const int nowCell = LayoutEngine::CellIndexAtPoint(layout_, pt, (int)renderItems_.size());
        if (nowCell != pendingLaunchCell_) {
          Log::Info(L"KI-231①: 松手点已移开（格 #" + std::to_wstring(pendingLaunchCell_) +
                    L" → #" + std::to_wstring(nowCell) + L"）→ 取消排队");
          pendingLaunchCell_ = -1;
        }
      }
      // ---- B5：内部拖动结束 —— 落点决定新顺序，改了顺序就落盘并记撤销 ----
      if (idrag_.active) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd_, &pt);
        const bool wasDrag = idrag_.moved;
        const int pressedIdx = idrag_.from;
        if (!wasDrag) {
          // ---- KI-232（2026-10-27，用户上报「鼠标交互不灵敏」）：**单击条目 = 启动** ----
          //   修前：这一击落到 `CommitInternalDrag` 的「未移动（按点击处理）」分支，而那个分支
          //   只写一行日志、**什么都不做** ⇒ 鼠标点条目 100% 无反应。启动只存在于键盘
          //   （Enter / 1-9），那条日志的原文就是"（启动归 B5 键盘路径）"。
          //   而设计-v6 §3/§5 的契约是「网格里**单击任意项直接启动**」「Shift+单击 = 以管理员运行」
          //   ⇒ 这是**契约缺口**，不是交互取舍。用户感知就是"点了没反应"。
          //   清理拖动状态（不走 CancelInternalDrag：那是"取消"语义，会给单击刷一条误导日志）
          idrag_.active = false;
          idrag_.moved = false;
          idrag_.from = -1;
          SetDropHighlight(-1);
          // 按下与抬起必须落在**同一项**（用户拖到别处再松手不算点击）
          int cell = -1;
          const HitPart part = HitTestPart(pt, &cell);
          const int idx = (part == HitPart::Cell) ? CellToItemIndex(cell) : -1;
          if (idx >= 0 && idx == pressedIdx) {
            LaunchCell(cell, GetKeyState(VK_SHIFT) < 0);   // Shift+单击 = 管理员（同一条契约）
          }
          return 0;
        }
        CommitInternalDrag(pt);
        return 0;
      }
      if (drag_.active) {
        const bool wasDrag = drag_.moved;
        drag_.active = false;
        drag_.moved = false;
        // 拖动结束后**不能**无条件 ReleaseCapture：展开态若正在用捕获兜底，
        //   释放掉就再也收不到"点到窗外"了。交给 SyncCapture 统一判断。
        SyncCapture();
        if (wasDrag) {
          // ---- B4i 决策 D-b：**松手时吸附**到最近桌面格点（验收 A25）----
          //   为什么放在这里而不是 WM_MOUSEMOVE：拖动中自由跟手才不会抖（与 Explorer 一致）。
          //   吸附后再夹一次（SnapThenClamp 内含），保证"格点对齐"与"完整可见"同时成立。
          // B4j：iconPx 用真实格口边长 —— 吸附步长是格口，图标本身也是格口大小，两者自洽。
          const int iconPx = CollapsedPx();
          const RECT work = mf::WorkAreaForPoint(lastPos_);
          const POINT before = lastPos_;
          const POINT snapped = SnapThenClamp(lastPos_, iconPx, work);
          if (snapped.x != before.x || snapped.y != before.y) {
            lastPos_ = snapped;
            SetWindowPos(hwnd_, nullptr, snapped.x, snapped.y, 0, 0,
                         SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
            RelayoutAndRedraw();
            Log::Info(L"FolderWindow: 拖动吸附 (" + std::to_wstring(before.x) + L"," +
                      std::to_wstring(before.y) + L") → (" + std::to_wstring(snapped.x) + L"," +
                      std::to_wstring(snapped.y) + L")");
          } else {
            Log::Info(L"FolderWindow: 拖动结束（已在格点上）→ (" + std::to_wstring(lastPos_.x) +
                      L"," + std::to_wstring(lastPos_.y) + L")");
          }
          // ---- KI-229：拖动全程的背板健康度（用户"玻璃背景闪动"上报的人工复核入口）----
          //   期望恒为「作废 0 次 / 断流 0 帧」。若再出现非 0，说明又有谁在拖动路径里清背板。
          Log::Info(L"KI-229: 拖动结束 → 背板作废 " +
                    std::to_wstring(backdropDrops_ - dragStatDrops0_) + L" 次 / 断流 " +
                    std::to_wstring(backdropMissFrames_ - dragStatMiss0_) + L" 帧");
        } else {
          // 没过阈值 = 点击 → 才触发展开/收起（否则"想点一下"会把挂件搬走）
          Log::Info(L"FolderWindow: 单击图标块 → 切换展开态");
          ToggleExpand();
        }
      }
      return 0;
    }

    case WM_CAPTURECHANGED: {
      // 两条语义共用一个消息，按当前状态区分：
      //   ① 拖动中 → 捕获被外力夺走（Alt-Tab / 系统菜单）：安全退出拖动态
      //   ② 展开态 + 激活兜底中 → 用户点到了窗外 ⇒ **这正是"面板外点击"**（不依赖激活状态，
      //      所以对后台进程也成立；这就是契约第 1 条路 SetCapture 的用途）
      const bool wasHeld = captureHeld_;
      captureHeld_ = false;
      if (selfReleasing_) return 0;   // 我们自己主动释放的，不是用户点击
      if (drag_.active) {
        drag_.active = false;
        drag_.moved = false;
        Log::Info(L"FolderWindow: 鼠标捕获被夺走 → 取消拖动");
      }
      // B5：内部排序同样要退出（否则插入线会一直亮着，下一次按下就会从"旧位置"开始）
      if (idrag_.active) CancelInternalDrag();
      if (expanded_ && wasHeld) {
        Log::Info(L"FolderWindow: 面板外点击（捕获转移）→ 收起");
        SetExpanded(false);
      }
      return 0;
    }

    case WM_CLOSE:
      mf::Log::Info(L"FolderWindow: 收到 WM_CLOSE，忽略（生命周期由 App 管理）");
      return 0;

    case WM_DESTROY:
      show_ = false;
      KillTimer(hwnd_, kAnimTimerId);
      // B5：窗口没了必须撤销 OLE 拖放注册（否则 RevokeDragDrop 要等 hwnd 销毁后才由系统清理，
      //   期间若有拖放落到这个 hwnd 会调用到已析构的宿主）
      UnregisterDropTarget();
      return 0;

    default:
      break;
  }
  // ---- B5：任何消息之后顺手取走后台复制的完成结果 ----
  //   为什么放在这里而不是只靠 WM_APP+10：动画期间的帧循环泵消息会**吞掉** WM_APP+10，
  //   若拖入恰好发生在动画期间，结果就得等到动画结束才被看到。这里给一条兜底。
  PumpDropCompletions();
  return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace mf
