#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include <windowsx.h>
#include "ui/DesktopGrid.h"
#include "ui/LayoutEngine.h"
#include "ui/BubbleWindow.h"
#include "capture/CaptureService.h"
#include "ui/Theme.h"

namespace mf {
using namespace folder_detail;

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
      RelayoutAndRedraw();
      return 0;

    case kDropReadyMessage:
      PumpDropCompletions();
      return 0;

    case kBackdropMsg: {
      // D77b：工作线程只置了"有结果"，这里在 UI 线程取走并落进背板缓存，
      //   再重画（跨线程不碰 D2D/窗口，与 B7a-2 同一口径）。
      bool unchanged = false;
      TakeBackdropIfReady(&unchanged);
      // 只有确实取到同一张宿主快照才跳过提交。保留旧抓帧路径和下方预热清理。
      if (!unchanged || capture_) UpdateLayeredContent(anim_.running() ? anim_.progress() : 1.0);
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
      if (contextMenuOpen_) return 0;
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ClientToScreen(hwnd_, &pt);
      int cell = -1;
      const MenuKind kind = MenuKindForPoint(pt, &cell);
      // TrackPopupMenuEx 会转移捕获。主动让出，避免误判为外部点击；
      // 返回后按当前展开状态恢复，即使取消菜单也能继续点外部收起。
      auto showMenu = [&]() {
        contextMenuOpen_ = true;
        SyncCapture();
        const int choice = kind == MenuKind::Panel ? ShowPanelMenu() : ShowItemMenu(cell);
        contextMenuOpen_ = false;
        if (hwnd_) SyncCapture();
        return choice;
      };
      if (kind == MenuKind::Panel) {
        // 展开态空白 / 收起态图标块 → 面板菜单（设计-v6 §3 / UI-v8 §5）
        const int id = showMenu();
        if (id != kPanelMenuNone) InvokePanelMenuItem(id);
        return 0;
      }
      if (kind == MenuKind::Item) {
        const int target = CellToItemIndex(cell);
        const uint64_t targetId = target >= 0 && (size_t)target < model_.size()
                                      ? model_[(size_t)target].itemId : 0;
        const int id = showMenu();
        if (id != kMenuNone) InvokeMenuItem(cell, id, targetId);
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
      ++frameTrace_.paintHandled;
      frameTrace_.lastPaintProgress = paintProgress;
      // ---- D57：**锁存**"动画仍在跑时收到的 WM_PAINT"的进度 ----
      //   为什么必须锁存（本轮实测的夹具失配）：D57 把点火从 `SetTimer` 换成自投消息之后，
      //   帧循环可能在**一次** `DispatchMessage` 里就跑完整段动画 ⇒ 夹具"派发返回后立刻看
      //   `animating()`"永远已经是 false，读不到中途值（实测 KI-179 由绿转红：
      //   "动画期间读到=0、WM_PAINT 处理次数=1"）。
      //   锁存点放在**处理的那一刻**（同一变量既用于重绘又用于记账，KI-102 纪律），
      //   于是判据不再依赖"派发粒度"；而动画结束后系统补发的那次 `wasRunning=false`，
      //   不会污染这里的值（这正是原注释担心的"读晚了会假红"）。
      if (wasRunning) {
        frameTrace_.paintDuringAnim = true;
        frameTrace_.paintProgressDuringAnim = paintProgress;
        ++frameTrace_.paintDuringAnimCount;
        // ---- 2026-11-03（KI-288）：动画期 **不重绘**，只把窗口标为有效 ----
        //   这一条是"打开动画强烈抖动"的主修：原来的 `UpdateLayeredContent(paintProgress)`
        //   每帧把整幅画面**再渲染一遍 + 再提交一遍**（内容与 Tick 刚提交的那帧逐值相同），
        //   而且发生在 `DwmFlush()` 之后、下一次采样之前 ⇒ 采样相位被推走 ⇒ 该帧多显示一个
        //   刷新周期（锯齿式顿挫）。分层窗（ULW）与 DComp 窗的画面都来自我们主动提交的位图，
        //   WM_PAINT 不承担任何出图职责 ⇒ 动画期跳过是**语义正确**的，不只是省时间。
        //   ⚠ 不要把它改成"按当前进度重绘"—— 那正是这里原来做的事，也是抖动来源。
        ++frameTrace_.paintSkippedDuringAnim;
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
    //   计数与 WM_TIMER 共用同一个 `frameTrace_.timerWakeDrives`：正常路径下每次动画恰好 1 次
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
      if (wp == kMicroAnimTimerId) {
        StepMicroAnim();
        return 0;
      }
      if (wp == kDropHoverExpandTimerId) {
        FireDropHoverExpand();
        return 0;
      }
      if (wp == kDragEdgePageTimerId) {
        FireDragEdgePage();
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
        drag_.panelDrag = false;
        Log::Info(L"FolderWindow: WM_CANCELMODE → 取消拖动");
      }
      // B5：内部排序同样要退出（否则插入线会一直亮着，下一次按下从旧位置开始）
      if (idrag_.active) CancelInternalDrag();
      ClearPendingLaunch();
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
          (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse ||
           anim_.kind() == AnimKind::Resize)) {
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
        MaybePrewarmBackdrop(true);
        drag_.active = true;
        drag_.moved = false;
        drag_.panelDrag = false;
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
        // 满员防误触：按住 Alt 或落点在格子外缘空白玻璃缝隙时，直接进入大窗口拖动而非误启动条目
        if (GetKeyState(VK_MENU) < 0 || !IsPointInCellContent(cell, pt)) {
          if (BeginPanelDrag(pt, false)) return 0;
        }
        focusedCell_ = cell;
        lastActivated_ = cell;
        // B7b-2 / 2026-12-29：按压反馈 + 轻柔微缩手感（松手后弹簧回弹）
        pressIndex_ = cell;
        pressAnimIndex_ = cell;
        pressScaleVel_ = 0.0f;
        hoverIndex_ = cell;
        hoverAlpha_ = 1.0f;
        EnsureMicroAnim();
        // ---- B5：条目格按下 = 内部排序的拖动候选（设计-v6 §7.9：不走 OLE，更跟手）----
        //   为什么不用图标块那条 drag_：那条是"搬窗口"，语义完全不同，共用会把两件事混起来。
        BeginInternalDrag(cell, &pt);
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
        ClearPendingLaunch();
        if (ShouldQueueClickDuringGrow(expanded_, anim_.running(), anim_.kind(), anim_.progress())) {
          const int idx = LayoutEngine::CellIndexAtPoint(layout_, pt, (int)renderItems_.size());
          if (idx >= 0) {
            pendingLaunchCell_ = idx;
            pendingLaunchPage_ = currentPage_;
            pendingLaunchAdmin_ = (GetKeyState(VK_SHIFT) < 0);
            pendingLaunchReleased_ = false;
            const int globalIdx = CellToItemIndex(idx);
            if (globalIdx >= 0 && (size_t)globalIdx < model_.size()) {
              pendingLaunchItemId_ = model_[(size_t)globalIdx].itemId;
              pendingLaunchHasItemId_ = true;
            }
            Log::Info(L"KI-231①: 生长动画期点击 → 排队格 #" + std::to_wstring(idx) +
                      L"（进度 " + std::to_wstring((int)(anim_.progress() * 100)) +
                      L"%，待动画落定并同格松手后启动）");
          }
        }
        if (pendingLaunchCell_ < 0) {
          // 多页分页圆点点击优先（在固定模式拖动之前拦截，避免点圆点被当作拖动）
          if (expanded_ && layout_.dotsVisible && layout_.pageCount > 1 &&
              !(anim_.running() &&
                (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse ||
                 anim_.kind() == AnimKind::Resize))) {
            const int dotCount = (std::min)(layout_.dotCount, 20);
            const int dotRadiusPx = (int)std::lround(layout_.dotRadiusDip * ((double)dpi_ / 96.0));
            const int hitR = (std::max)(DipToPx(8, dpi_), dotRadiusPx + DipToPx(4, dpi_));
            const int hitR2 = hitR * hitR;
            for (int i = 0; i < dotCount; ++i) {
              const int ddx = pt.x - layout_.dotCenters[i].x;
              const int ddy = pt.y - layout_.dotCenters[i].y;
              if (ddx * ddx + ddy * ddy <= hitR2) {
                if (SetPage(i)) {
                  Log::Info(L"FolderWindow: 单击分页圆点 → 第 " + std::to_wstring(i + 1) + L" 页");
                }
                return 0;
              }
            }
          }
          // 缩放模式与固定模式均允许从展开大面板空白区拖动移动大窗口（松手未拖动则保持展开、不收起）
          if (!BeginPanelDrag(pt, false)) {
            Log::Info(L"FolderWindow: 单击面板空白（无动作）");
          }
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
        if (expanded_ && !fixedMode_) {
          Log::Info(std::wstring(L"FolderWindow: 面板外部点击 → 收起 [pt=(") +
                    std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) + L")]");
          SetExpanded(false);
        }
      }
      return 0;
    }

    case WM_MBUTTONDOWN: {
      // 满员防误触快捷方式：展开面板任意位置（包括图标上）按下中键均可直接拖动大窗口
      if (expanded_) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd_, &pt);
        const HitPart part = HitTestPart(pt);
        if (part == HitPart::Cell || part == HitPart::Panel) {
          BeginPanelDrag(pt, true);
        }
      }
      return 0;
    }

    case WM_MBUTTONUP: {
      if (drag_.active && drag_.middleButton) {
        FinishPanelDrag();
      }
      return 0;
    }

    case WM_MOUSELEAVE:
      // B7b-2：鼠标离开窗口 ⇒ 悬停高光必须消失，随动光向平滑归零
      trackingLeave_ = false;
      if (!drag_.active && !idrag_.active) {
        const bool hadHover = (hoverIndex_ >= 0);
        hoverIndex_ = -1;
        hoverAlpha_ = 0.0f;
        lightShiftTarget_ = 0.0f;
        if (std::fabs(lightShiftDeg_) > 0.1f) {
          EnsureMicroAnim();
        }
        if (hadHover) RelayoutAndRedraw();
      }
      return 0;

    case WM_MOUSEMOVE: {
      // ---- B5：内部排序期间只更新插入位，不动窗口位置；拖出展开面板则转入 OLE 拖出 ----
      if (idrag_.active) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd_, &pt);
        UpdateInternalDrag(pt);
        HandoffInternalDragToDragOut(pt);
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
      if (drag_.panelDrag) {
        const int pw = drag_.startPanel.right - drag_.startPanel.left;
        const int ph = drag_.startPanel.bottom - drag_.startPanel.top;
        const int wantL = drag_.startPanel.left + dx;
        const int wantT = drag_.startPanel.top + dy;
        const RECT work = mf::WorkAreaForPoint(POINT{wantL + pw / 2, wantT + ph / 2});
        const int maxL = (work.right - pw > work.left) ? (work.right - pw) : work.left;
        const int maxT = (work.bottom - ph > work.top) ? (work.bottom - ph) : work.top;
        const int cl = std::clamp(wantL, (int)work.left, maxL);
        const int ct = std::clamp(wantT, (int)work.top, maxT);
        const POINT tgt{
            (int)std::lround((double)cl + (double)pw / 2.0 - drag_.anchorCenterOffX),
            (int)std::lround((double)ct + (double)ph / 2.0 - drag_.anchorCenterOffY),
        };
        if (tgt.x != lastPos_.x || tgt.y != lastPos_.y || !hasLastPos_) {
          lastPos_ = tgt;
          hasLastPos_ = true;
          RelayoutAndRedraw(true);
          FollowBackdrop();
        }
        return 0;
      }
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
      // B7b-2 / 2026-12-29：松手即撤按压态并触发弹簧回弹至 1.0×
      if (pressIndex_ >= 0) {
        pressAnimIndex_ = pressIndex_;
        pressIndex_ = -1;
        EnsureMicroAnim();
        RelayoutAndRedraw();
      }
      // ---- 2026-10-28（KI-231①）：动画期排队的点击 —— 松手点必须仍落在同一页同一项 ----
      //   （用户按下后拖到别处、翻页或 Undo 改模型后再松手都不算原项点击）
      if (pendingLaunchCell_ >= 0) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd_, &pt);
        const int nowCell = LayoutEngine::CellIndexAtPoint(layout_, pt, (int)renderItems_.size());
        if (currentPage_ != pendingLaunchPage_ || nowCell != pendingLaunchCell_) {
          Log::Info(L"KI-231①: 松手点已移开或翻页（格 #" + std::to_wstring(pendingLaunchCell_) +
                    L" → #" + std::to_wstring(nowCell) + L"）→ 取消排队");
          ClearPendingLaunch();
        } else if (anim_.running()) {
          pendingLaunchReleased_ = true;
        } else {
          FlushPendingLaunch();
        }
      }
      // ---- B5：内部拖动结束 —— 落点决定新顺序，改了顺序就落盘并记撤销 ----
      if (idrag_.active) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd_, &pt);
        const bool wasDrag = idrag_.moved;
        const int pressedIdx = idrag_.from;
        const uint64_t pressedItemId = idrag_.fromItemId;
        const bool pressedHasItemId = idrag_.hasItemId;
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
          idrag_.fromItemId = 0;
          idrag_.hasItemId = false;
          SetDropHighlight(-1);
          SyncCapture();
          // 按下与抬起必须落在**同一项**（用户拖到别处或期间模型变化都不算原项点击）
          int cell = -1;
          const HitPart part = HitTestPart(pt, &cell);
          const int idx = (part == HitPart::Cell) ? CellToItemIndex(cell) : -1;
          const bool sameItem = pressedHasItemId
              ? (idx >= 0 && (size_t)idx < model_.size() &&
                 model_[(size_t)idx].itemId == pressedItemId)
              : (idx >= 0 && idx == pressedIdx);
          if (sameItem) {
            LaunchCell(cell, GetKeyState(VK_SHIFT) < 0);   // Shift+单击 = 管理员（同一条契约）
          }
          return 0;
        }
        CommitInternalDrag(pt);
        return 0;
      }
      if (drag_.active && !drag_.middleButton) {
        if (drag_.panelDrag) {
          FinishPanelDrag();
          return 0;
        }
        const bool wasDrag = drag_.moved;
        drag_.active = false;
        drag_.moved = false;
        drag_.panelDrag = false;
        drag_.middleButton = false;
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
          if (positionCommitted_) positionCommitted_();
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
        drag_.panelDrag = false;
        drag_.middleButton = false;
        Log::Info(L"FolderWindow: 鼠标捕获被夺走 → 取消拖动");
      }
      // B5：内部排序同样要退出（否则插入线会一直亮着，下一次按下就会从"旧位置"开始）
      if (idrag_.active) CancelInternalDrag();
      if (expanded_ && wasHeld && !fixedMode_) {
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
      StopMicroAnim();
      CancelDragTimers();
      KillTimer(hwnd_, kAnimTimerId);
      // B5：窗口没了必须撤销 OLE 拖放注册（否则 RevokeDragDrop 要等 hwnd 销毁后才由系统清理，
      //   期间若有拖放落到这个 hwnd 会调用到已析构的宿主）
      UnregisterDropTarget();
      return 0;

    default:
      break;
  }
  // 保留投递失败时的兜底。正常完成由 kReadyMessage 主动唤醒窗口。
  PumpDropCompletions();
  return DefWindowProcW(hwnd_, msg, wp, lp);
}

bool FolderWindow::BeginPanelDrag(POINT ptScreen, bool middleButton) {
  if (!expanded_) return false;
  if (anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse ||
       anim_.kind() == AnimKind::Resize)) {
    return false;
  }
  drag_.active = true;
  drag_.moved = false;
  drag_.panelDrag = true;
  drag_.middleButton = middleButton;
  drag_.startScreen = ptScreen;
  drag_.startWin = hasLastPos_ ? lastPos_ : POINT{rect().left, rect().top};
  drag_.startPanel = layout_.panel;
  const double bcx = (layout_.collapsedIconRect.left + layout_.collapsedIconRect.right) / 2.0;
  const double bcy = (layout_.collapsedIconRect.top + layout_.collapsedIconRect.bottom) / 2.0;
  drag_.anchorCenterOffX = bcx - (double)drag_.startWin.x;
  drag_.anchorCenterOffY = bcy - (double)drag_.startWin.y;
  const int sysDrag = (std::max)((int)GetSystemMetrics(SM_CXDRAG),
                                 (int)GetSystemMetrics(SM_CYDRAG));
  const int dipDrag = DipToPx(6, dpi_);
  drag_.threshold = (std::max)(sysDrag, dipDrag);
  dragStatDrops0_ = backdropDrops_;
  dragStatMiss0_ = backdropMissFrames_;
  SyncCapture();
  Log::Info(std::wstring(L"FolderWindow: 展开大面板进入拖动候选（") +
            (fixedMode_ ? L"固定模式" : L"缩放模式") +
            (middleButton ? L"/中键" : L"") + L"，阈值 " +
            std::to_wstring(drag_.threshold) + L"px）");
  return true;
}

void FolderWindow::FinishPanelDrag() {
  const bool wasDrag = drag_.moved;
  drag_.active = false;
  drag_.moved = false;
  drag_.panelDrag = false;
  drag_.middleButton = false;
  SyncCapture();
  if (wasDrag) {
    Log::Info(L"FolderWindow: 展开大面板拖动结束 → (" + std::to_wstring(lastPos_.x) +
              L"," + std::to_wstring(lastPos_.y) + L")");
    if (positionCommitted_) positionCommitted_();
  }
}

}  // namespace mf
