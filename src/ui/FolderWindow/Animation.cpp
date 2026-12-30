#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include "ui/LayoutEngine.h"
#include "capture/CaptureService.h"

namespace mf {
using namespace folder_detail;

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
  ++frameTrace_.timerWakeDrives;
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
    frameTotals_.sumPumpMs += (anim_.Now() - tIterMid);
    frameTotals_.sumIterMs += (anim_.Now() - tIter0);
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
  if (anim_.running() && anim_.kind() == AnimKind::Resize &&
      resizeFromRect_.right > resizeFromRect_.left &&
      resizeFromRect_.bottom > resizeFromRect_.top &&
      resizeToRect_.right > resizeToRect_.left &&
      resizeToRect_.bottom > resizeToRect_.top) {
    *collapsed = resizeFromRect_;
    *expanded = resizeToRect_;
    return *collapsed;
  }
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
    if (k == AnimKind::Expand || k == AnimKind::Collapse || k == AnimKind::Resize) {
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
    if (pendingLaunchCell_ >= 0 && pendingLaunchReleased_) {
      FlushPendingLaunch();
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
  frameTotals_.sumFlushMs += (tFlush1 - tFlush0);
  frameTotals_.sumWorkMs += (tFlush0 - t0);

  const double t1 = anim_.Now();
  frameTotals_.lastFrameMs = t1 - t0;
  // 帧间隔（相邻两帧起点之差）——DwmFlush 若真的在"等垂直同步"，这一项会稳定在刷新周期附近；
  //   若它毫无作用，这一项与 CPU 耗时同量级。两者之差就是"它到底做了什么"的判据。
  if (frameTrace_.hasPrevFrameStart) {
    const double interval = t0 - frameTrace_.prevFrameStartMs;
    if (interval > frameTrace_.maxFrameIntervalMs) frameTrace_.maxFrameIntervalMs = interval;
    frameTotals_.sumIntervalMs += interval;
    ++frameTrace_.intervalCount;
  }
  // ---- D54：逐帧原始样本（探针据此算"分布"，平均值量不出抖动 —— 见头文件 frameSample 说明）----
  //   ⚠ `intervalMs` 与上面刚算的**同一口径**（相邻两帧起点之差），不另算一份（避免两处口径分叉）；
  //     D54 探针的判别量由它派生：**抖动率**（间隔 >1.5×刷新 ∧ 该间隔内位移可见）与
  //     可见运动样本的间隔中位数；**节拍源**计数另记（见 WM_TIMER 处）。
  //   ⚠ 这里**不再**记 `cRefresh`：它被实测证明是按需合成计数（差值恒 1），当"上屏保持帧数"是
  //     假判据 —— 见本文件顶部 `SampleCompositionRefresh` 的删除留痕。
  //   记在 `frameTrace_.prevFrameStartMs = t0` **之前**：要用到上一帧的起点。
  if (frameTrace_.frameSampleCount < kMaxFrameSamples) {
    FrameSample& s = frameTrace_.frameSamples[frameTrace_.frameSampleCount++];
    s.intervalMs = frameTrace_.hasPrevFrameStart ? (t0 - frameTrace_.prevFrameStartMs) : 0.0;
    s.progress = anim_.progress();
  }
  frameTrace_.prevFrameStartMs = t0;
  frameTrace_.hasPrevFrameStart = true;
  ++frameTotals_.framesInWindow;
  frameTotals_.sumFrameMs += frameTotals_.lastFrameMs;
  if (frameTotals_.lastFrameMs > 16.7) ++frameTotals_.overBudgetFrames;
  if (frameTotals_.lastFrameMs > frameTotals_.maxFrameMs) frameTotals_.maxFrameMs = frameTotals_.lastFrameMs;

  if (!anim_.running()) {
    // B7a-2：收起动画结束 ⇒ 退订（展开态则保持，面板开着时要继续跟随桌面变化）
    if (!expanded_) StopBackdropCapture();
    // 动画结束：落定终态（progress 已到 1，再画一帧确保是完整画面）
    // ⚠ 2026-10-15（B7c）：把**平均帧耗时/平均帧间隔**一并落进日志 —— 判"帧数被什么限制"
    //   要看的是这两个数：帧耗时小、间隔大 ⇒ 瓶颈在**唤醒节拍**（定时器粒度/vsync 对齐），
    //   不在计算量（v8 §B.5 原假设"瓶颈在每帧固定开销"就是被这组数否证的）。
    wchar_t buf[420]{};
    const double n = (frameTotals_.framesInWindow > 0) ? (double)frameTotals_.framesInWindow : 1.0;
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
               (int)anim_.kind(), anim_.effectiveDurationMs(), frameTotals_.framesInWindow, avgFrameMs(), frameTotals_.maxFrameMs,
               avgFrameIntervalMs(), frameTrace_.maxFrameIntervalMs, frameTotals_.sumWorkMs / n, frameTotals_.sumFlushMs / n,
               frameTotals_.overBudgetFrames, frameTrace_.timerWakeDrives, frameTrace_.frameSampleCount,
               frameTotals_.sumRenderMs / n, frameTotals_.sumSubmitMs / n, frameTotals_.sumPumpMs / n, frameTotals_.sumIterMs / n,
               frameTrace_.paintDuringAnimCount, frameTrace_.paintSkippedDuringAnim, animCanvasResizes_);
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

}  // namespace mf
