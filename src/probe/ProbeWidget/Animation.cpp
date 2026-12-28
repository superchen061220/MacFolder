#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include <cmath>

namespace mf::probe {
void WidgetCases::Animation() {
  // ================= ⑤ 动画（B4 切片 4） =================
  gate.Row(L"\n## 动画（展开 500ms / 收起 360ms —— D30 契约变更后）");
  {
    // ★★ 2026-10-14 关键前置：本机 `SPI_GETCLIENTAREAANIMATION` **实测 = 0**
    //   （设置→辅助功能→视觉效果→"动画效果"关闭；与注册表 MinAnimate=1 是**两个**设置，
    //    前者才是 UI-v4 §7「降级」引用的那个）。而本段断言的是**动画本身的行为**。
    //   ⇒ 若不把开关钉死，这一段就在**断言一个契约说本机应当禁用的行为**，
    //     于是同一份代码"在动画关的机器上必红、在开的机器上必绿"——**结论依赖机器状态**，
    //     正是本项目明令禁止的（时钟注入就是为了消除这类依赖）。
    //   故：本段**强制开**；降级行为另设独立段落断言（下 ⑤-c），两件事分开验。
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    // ⚠ 探针**没有消息循环**，动画帧由 WM_TIMER 驱动 —— 所以必须自己 TickAnimation()。
    //   这本身也是一条验收：Tick 的返回值就是"本帧该不该重绘"，动画结束必须转 false。
    widget.ResetFrameStats();
    const bool started = widget.SetExpanded(true);
    gate.Check(L"展开启动动画", started && widget.animating(), L"animating=1");

    int ticks = 0;
    const double t0 = mf::Animator{}.Now();
    while (widget.animating() && ticks < 400) {
      if (widget.TickAnimation()) ++ticks;
      Sleep(2);   // 让真实时钟前进，动画才能推进到结束
    }
    const double elapsed = mf::Animator{}.Now() - t0;
    // ---- D45（2026-10-16 用户：「不锁帧率了」）判据随之改变 ----
    //   原判据（D35）：`ticks == kFrameLockCount`（帧数**精确** 60，时长只记不判）。
    //     D35 的理由是"帧数锁定后时长是**结果**、不是契约"。
    //   现在取消锁定 ⇒ **时长重新成为契约**，帧数变成**结果**（= 时长 ÷ 刷新周期）。
    //   ⇒ 判据换成「时长 ≈ 契约」，帧数只记不判。
    //   ⚠ 容差由来（实测，不拍脑袋）：展开契约 500ms，弹簧按 `Omega0ForDuration(500)` 标定、
    //     由几何静止判据停下 ⇒ 实测落在契约附近（见下方打印）。容差取 **±25%**：
    //     下界防"没播动画/秒退"，上界防"停在半路/爬太久"，同时容忍探针循环的 `Sleep(2)` 粒度。
    gate.Check(L"D45 展开动画时长 ≈ 500ms 契约（±25%，取消帧数锁定后时长即契约）",
          elapsed >= 375.0 && elapsed <= 625.0,
          L"实测=" + std::to_wstring((int)elapsed) + L"ms 契约=500ms 容差=[375,625] "
          L"帧数=" + std::to_wstring(ticks) + L"（帧数仅诊断 —— D45 起它是结果不是契约）");
    gate.Check(L"动画期间持续出帧", ticks >= 10, L"ticks=" + std::to_wstring(ticks));
    gate.Check(L"动画结束后不再出帧（零重绘）", !widget.TickAnimation(), L"");
    // 帧时统计（A3）：本机是开发机，负载不可控，故只断言"统计被采集到 + 无异常值"
    gate.Check(L"帧时统计已采集", widget.framesInWindow() > 0 && widget.maxFrameMs() >= 0.0,
          L"frames=" + std::to_wstring(widget.framesInWindow()) + L" maxMs=" +
              std::to_wstring((int)widget.maxFrameMs()));
    gate.Check(L"超预算帧比例 < 20%（开发机负载放宽）",
          widget.framesInWindow() == 0 ||
              (double)widget.overBudgetFrames() / (double)widget.framesInWindow() < 0.20,
          L"over=" + std::to_wstring(widget.overBudgetFrames()) + L"/" +
              std::to_wstring(widget.framesInWindow()));
  }
  {
    // 收起动画（360ms —— D30 契约变更后）
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    widget.ResetFrameStats();
    const bool started = widget.SetExpanded(false);
    gate.Check(L"收起启动动画", started && widget.animating(), L"");
    int ticks = 0;
    const double tC0 = mf::Animator{}.Now();
    while (widget.animating() && ticks < 400) {
      if (widget.TickAnimation()) ++ticks;
      Sleep(2);
    }
    const double collapseElapsed = mf::Animator{}.Now() - tC0;
    gate.Check(L"D39 收起动画结束且窗口回正方形包围盒", !widget.animating() &&
          (widget.rect().right - widget.rect().left) == expColW &&
          (widget.rect().bottom - widget.rect().top) == expColH,
          L"ticks=" + std::to_wstring(ticks) + L" win=" + RectStr(widget.rect()) + L" 期望=" +
              std::to_wstring(expColW) + L"x" + std::to_wstring(expColH));
    // ---- D45：收起时长**回到 360ms 契约**（这正是取消锁帧要解决的问题）----
    //   ⚠ 实测对照（本轮）：锁帧时收起恒为 ~531ms（1.48x 契约，因为它被锁成与展开同帧数）；
    //     取消锁帧后按时长契约驱动 ⇒ 应落回 360ms 附近。
    //   容差 ±25%：下界防"秒退"，上界防"没走完/爬太久"。
    gate.Check(L"D45 收起动画时长 ≈ 360ms 契约（±25%，锁帧时恒为 ~531ms）",
          collapseElapsed >= 270.0 && collapseElapsed <= 450.0,
          L"实测=" + std::to_wstring((int)collapseElapsed) + L"ms 契约=360ms 容差=[270,450] "
          L"帧数=" + std::to_wstring(ticks) + L"（帧数仅诊断）");
  }

  // ================= ⑤-b 反向连续性 + 动画期命中（2026-10-21） =================
  //   两个都是用户能直接看到的"抽一下"，且都来自**同一类错误：画面是中间态、判定用终态**。
  //     · 反向：旧 `Start()` 把 progress 归零，而收起的几何是 t=1−progress
  //       ⇒ 展开到一半点外部，窗口**先跳到全尺寸**再收缩。
  //     · 命中：`hitTable_` 是终态几何，面板以块中心为中心 ⇒ 终态的中间格正好盖住
  //       "原来图标那一点" ⇒ 展开中再点图标会命中 cells[4]（启动/拖拽条目）。
  //   用**虚拟时钟**把"反向发生在 52%"钉成确定事实，不依赖机器负载。
  gate.Row(L"\n## 反向连续性与动画期命中（2026-10-21）");
  {
    auto sameRect = [](const RECT& a, const RECT& b) {
      return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
    };
    double fakeNow = 0.0;
    widget.animatorForTest().SetClock([&fakeNow]() { return fakeNow; });
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    // 上段末尾已收起；点取"块中心"（收起态 layout.icon == 块，屏幕坐标）
    const RECT blk = widget.layout().icon;
    const POINT pBlk{(blk.left + blk.right) / 2, (blk.top + blk.bottom) / 2};
    const RECT initialWindow = widget.rect();

    widget.SetExpanded(true);
    fakeNow = 100.0;   // 500ms 的 20% ⇒ 弹簧值 ≈0.524
    widget.TickAnimation();
    const double pExpand = widget.animatorForTest().progress();
    const RECT rExpand = widget.rect();

    int hitCell = -1;
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pBlk, &hitCell);
    gate.Check(L"动画期命中：块中心不再命中终态条目格（防误启动/误拖拽）",
          hp != mf::FolderWindow::HitPart::Cell,
          L"命中=" + std::to_wstring((int)hp) + L" 格号=" + std::to_wstring(hitCell) +
              L"（修复前会命中 cells[4]）");
    gate.Check(L"动画期命中：当前玻璃内一律算内部（不因动画而收起）",
          hp == mf::FolderWindow::HitPart::Panel, L"命中=" + std::to_wstring((int)hp));

    const bool reversed = widget.SetExpanded(false);
    const double pCollapse = widget.animatorForTest().progress();
    gate.Check(L"反向启动：状态切换成功且仍在动画中", reversed && widget.animating(), L"");
    gate.Check(L"反向接续：收起起点 == 1 − 展开进度（几何连续）",
          std::fabs(pCollapse - (1.0 - pExpand)) <= 1e-12,
          L"p展开=" + std::to_wstring(pExpand) + L" 收起起点=" + std::to_wstring(pCollapse));
    const RECT rReversed = widget.rect();
    gate.Check(L"反向首帧：窗口矩形不跳变（修前会先跳到终态）", sameRect(rExpand, rReversed),
          L"前=" + RectStr(rExpand) + L" 后=" + RectStr(rReversed));
    const int wantSeg = (int)std::lround(360.0 * (1.0 - pCollapse));
    gate.Check(L"反向段时长按剩余距离缩放（不再用整段 360ms 爬一小截）",
          widget.animatorForTest().effectiveDurationMs() == wantSeg,
          L"实测=" + std::to_wstring(widget.animatorForTest().effectiveDurationMs()) +
              L"ms 期望=" + std::to_wstring(wantSeg) + L"ms（=360×剩余距离）");

    fakeNow = 5000.0;
    int guard = 0;
    while (widget.animating() && guard++ < 50) widget.TickAnimation();
    gate.Check(L"反向段能正常结束并落回收起包围盒",
          !widget.animating() && sameRect(widget.rect(), widget.layout().collapsedWidgetRect),
          L"win=" + RectStr(widget.rect()) + L" 收起=" +
              RectStr(widget.layout().collapsedWidgetRect));

    // 从不同阶段反向，比较最初的屏幕坐标，避免窗口与布局同时漂移却相互吻合。
    int stable = 0;
    for (int elapsed : {16, 48, 100, 210, 340, 550}) {
      widget.SetExpanded(true);
      fakeNow += elapsed;
      widget.TickAnimation();
      widget.SetExpanded(false);
      fakeNow += 1000;
      widget.TickAnimation();
      if (!widget.animating() && sameRect(initialWindow, widget.rect()) &&
          sameRect(blk, widget.layout().icon)) ++stable;
    }
    gate.Check(L"连续开合及中途反向后窗口与图标回到最初屏幕坐标",
               stable == 6, L"稳定轮次=" + std::to_wstring(stable) + L"/6");

    widget.animatorForTest().SetClock(mf::Animator::Clock{});   // 恢复真实时钟，别泄漏给后续段落
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
  }

  // ================= ⑤-c 缓动曲线正确性（2026-10-14 修正的回归门）=================
  // 为什么必须单独立段：旧实现 `1-(1-t)^3` 把**参数式 y(t)** 当成了 CSS 的
  //   "**x 处的 y**"，最大偏差 0.2658 进度（≈80ms/300ms，出现在 x≈0.18）。
  //   ⚠ 2026-10-15 契约变更（D30）：展开曲线改为 `cubic-bezier(.4,0,.2,1)`、时长 500ms。
  //     本段的期望值**同步更新**为独立复算值（tools/recheck/mock-transition-timing.py 的求解器）：
  //     0.2→0.133947  0.4→0.613595  0.6→0.875968  0.8→0.975268
  gate.Row(L"\n## 缓动曲线（cubic-bezier 语义：x 处的 y，而非 y(t)）");
  {
    struct Case { double x; double want; };
    // 展开 cubic-bezier(.4,0,.2,1)：四个独立复算点（500ms，Material standard）
    const Case expand[] = {{0.2, 0.133947}, {0.4, 0.613595}, {0.6, 0.875968}, {0.8, 0.975268}};
    for (const Case& c : expand) {
      const double got = mf::Animator::EaseWith(c.x, 0.4, 0.0, 0.2, 1.0);
      const std::wstring nm = L"展开曲线 cubic-bezier(.4,0,.2,1) @ x=" + std::to_wstring(c.x);
      gate.Check(nm.c_str(),
            std::fabs(got - c.want) < 1e-5,
            L"实测=" + std::to_wstring(got) + L" 期望=" + std::to_wstring(c.want));
    }
    // 与"旧实现"必须**可区分**：若有人改回 1-(1-t)^3，下面这条必须报红
    {
      const double bez = mf::Animator::EaseWith(0.2, 0.4, 0.0, 0.2, 1.0);
      const double oldImpl = 1.0 - std::pow(1.0 - 0.2, 3.0);
      gate.Check(L"展开曲线与旧实现 1-(1-t)^3 可区分（@x=0.2 差 >0.2）",
            std::fabs(bez - oldImpl) > 0.2,
            L"bezier=" + std::to_wstring(bez) + L" 旧=" + std::to_wstring(oldImpl));
    }
    // 收起 cubic-bezier(.4,0,.6,1)：关于 (0.5,0.5) 中心对称 ⇒ x=0.5 处恰为 0.5
    {
      const double half = mf::Animator::EaseWith(0.5, 0.4, 0.0, 0.6, 1.0);
      gate.Check(L"收起曲线 cubic-bezier(.4,0,.6,1) @ x=0.5 → 0.5（对称性）",
            std::fabs(half - 0.5) < 1e-6, L"实测=" + std::to_wstring(half));
    }
    // 端点与单调性（对三条曲线统一验；单调性用密集采样）
    for (int which = 0; which < 3; ++which) {
      const wchar_t* nm = (which == 0) ? L"展开" : (which == 1) ? L"收起" : L"翻页";
      double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
      if (which == 0) { x1 = 0.4; y1 = 0.0; x2 = 0.2; y2 = 1.0; }
      else if (which == 1) { x1 = 0.4; y1 = 0.0; x2 = 0.6; y2 = 1.0; }
      else { x1 = 0.0; y1 = 0.0; x2 = 0.58; y2 = 1.0; }
      const double e0 = mf::Animator::EaseWith(0.0, x1, y1, x2, y2);
      const double e1 = mf::Animator::EaseWith(1.0, x1, y1, x2, y2);
      bool mono = true;
      double prev = -1.0;
      for (int i = 0; i <= 1000; ++i) {
        const double ev = mf::Animator::EaseWith(i / 1000.0, x1, y1, x2, y2);
        if (ev < prev - 1e-9) { mono = false; break; }
        prev = ev;
      }
      const std::wstring nmStr = std::wstring(nm) + L"曲线：端点 0→1 且单调不减";
      gate.Check(nmStr.c_str(),
            std::fabs(e0) < 1e-12 && std::fabs(e1 - 1.0) < 1e-12 && mono,
            std::wstring(L"Ease(0)=") + std::to_wstring(e0) + L" Ease(1)=" + std::to_wstring(e1) +
                L" 单调=" + (mono ? L"1" : L"0"));
    }
    // 无过冲（本曲线**不是**弹簧；"近似弹簧"是措辞不严谨）——用值域断言钉住这个事实
    {
      double ymax = -1e9;
      for (int i = 0; i <= 10000; ++i) {
        const double yv = mf::Animator::EaseWith(i / 10000.0, 0.4, 0.0, 0.2, 1.0);
        if (yv > ymax) ymax = yv;
      }
      gate.Check(L"展开曲线无过冲（y 最大值恰为 1.0，非弹簧）", ymax <= 1.0 + 1e-9 && ymax > 0.999,
            L"实测 ymax=" + std::to_wstring(ymax));
    }
    // 非法横坐标控制点（x1/x2 越界 ⇒ 曲线不单调、反解无意义）必须退回线性、**绝不出 NaN**
    {
      const double bad = mf::Animator::EaseWith(0.5, 1.5, 0.0, 0.5, 1.0);
      gate.Check(L"对抗性输入：x 控制点越界 → 退化为线性且非 NaN",
            !std::isnan(bad) && std::fabs(bad - 0.5) < 1e-12, L"实测=" + std::to_wstring(bad));
      const double nanIn = mf::Animator::EaseWith(std::nan(""), 0.4, 0.0, 0.2, 1.0);
      gate.Check(L"对抗性输入：传入 NaN → 不产生未定义值",
            !std::isnan(nanIn), L"实测=" + std::to_wstring(nanIn));
    }

    // ★★ 关键：以上都只测了**静态求解器** `EaseWith`。而产品走的是**实例** `Ease()` 分派
    //   （按 AnimKind 选曲线）+ `AdvanceTo()` 推进。**只测求解器 = 分派器无人看管** ——
    //   这正是一次门禁 0 双向证明当场抓到的盲区：把 Expand 分支改回 `1-(1-t)^3`，
    //   上面 12 条断言**全绿**（因为它们是直接调 EaseWith 的），缺陷从门禁底下走过去了。
    //   ⇒ 必须用**真实路径**（Start + AdvanceTo，注入虚拟时钟）断言 progress 的数值。
    //   这正是 KI-082「断言没触达被测机制」的同族第四次，故这里显式留注。
    //
    // ⚠⚠ 2026-10-16（D41）**期望值来源变更**：驱动已由"时长 + cubic-bezier"改为**物理弹簧**
    //   （用户：「能不能完全复刻苹果那样的丝滑效果」⇒ 选"两步都做"）。
    //   因此本条不再断言"bezier 曲线上的点"，改为断言**弹簧解析解**在同一时刻的取值 ——
    //   且期望值**独立复算**（不调产品的 SpringValueAt，避免同义反复）：
    //     ζ = damping/(2√(k·m))；标定口径见 Animator.h 的 Omega0ForDuration（D53 = 值口径）；**欠阻尼分支**
    //     `y(t) = 1 − e^(−ζω₀t)[cos(ω₁t) + (ζω₀/ω₁)·sin(ω₁t)]`
    //   ⚠⚠ 2026-10-16（D42）ζ 由 0.997 调到 **0.80**（苹果区间）⇒ 期望值随 ζ 改变。
    //   ⚠⚠ 2026-10-16（D45）**取消帧数锁定**后，生长类动画首次真正走弹簧，
    //     当场暴露出 ω₀ 标定的口径错误（欠阻尼下用"瞬时残差"判静止 ⇒ 提前停）；
    //     标定口径：D41 临界支 6.6384 → D45 包络 4.60517 → **D53 值口径（本轮）**，
    //     且 `Omega0ForDuration` 带 ζ 参数 ⇒ **本组期望值全部随之重算**。
    //     期望值来源：`tools/recheck/mock-d53-shape.py`（独立复算，不调产品函数）。
    //   ⚠⚠ **ζ 必须由产品默认 SpringConfig 派生，不能沿用"0.80"这个近似值** ——
    //     实测踩过：配置 (k=170,c=20.86,m=1) 派生的 ζ = **0.799944483368**，
    //     与字面 0.80 差 5.55e-5，足以让本组 1e-5 容差的断言**全红**（差 4.4e-5）。
    //     ⇒ 下面用 `springForTest()` 派生，保证探针与产品对 ζ 的理解**同源**（KI-102 同族教训）。
    //   ⚠ **x=0.8 处实测 1.010989 > 1 —— 那是过冲**（"苹果味"的来源，不是缺陷）。
    //     故本组断言不能写成"progress ≤ 1"；过冲的存在与幅度另由专门用例断言（见下）。
    // ⚠⚠ 2026-10-16（D53）**口径第三次修正**：期望值由"包络口径"改为"**值口径**"。
    //   为什么（逐帧实测，known-issues §47 KI-168）：包络到 1% 时**值**还可以差 1.36%，
    //   旧口径 `y(dur)=1.0136`（= 2.45px @275px），而 ζ<1 的弹簧在 **72.3%** 处先穿过 1
    //   ⇒ 渲染侧 `p ≥ 1 → 终态` 把它夹住 ⇒ **运动在 72% 处硬停**（展开 7 帧、收起 6/22 帧
    //   与静止终态**逐字节相同**）。
    //   新口径：φ = atan(√(1−ζ²)/ζ)，形状档取"回落穿越"落在 dur ⇒
    //     ω₁ = (2π − φ)/dur、ω₀ = ω₁/√(1−ζ²) ⇒ **y(dur) ≡ 1**（末帧吸附不再有跳变）。
    //   期望值来源：`tools/recheck/mock-d53-shape.py`（独立复算，不调产品函数）。
    {
      const mf::Animator::SpringConfig dsc{};   // 产品默认配置
      const double zeta = dsc.damping / (2.0 * std::sqrt(dsc.stiffness * dsc.mass));
      // ---- D53 ① 标定的**定义性质**：值在 dur 处落到目标 ----
      //   欠阻尼支（ζ<1，"回落穿越"标定）：**精确**落 1（残差 ≤1e-9）。
      //   临界支（ζ≥1）：数学上**到不了** 1（`1−e^(−x)(1+x)=1` 只在 x→∞ 成立），
      //     标定口径改成"残差恰为 kRestValueTol"（由 kCritSettleExponent 解出）。
      //     ⚠ 2026-10-20（ζ 改 1.0）：必须按支分别断言，否则会把**正确的**临界曲线判成缺陷。
      for (int dur : {500, 360, 220}) {
        const double yd = mf::Animator::SpringValueAtScaled(
            (double)dur, zeta, mf::Animator::Omega0ForDuration(dur, zeta));
        const double resid = std::fabs(yd - 1.0);
        if (zeta < 1.0) {
          gate.Check(L"D53 标定：值在 dur 处**精确**落 1（过冲不再被渲染侧夹掉）",
                resid <= 1e-9,
                L"dur=" + std::to_wstring(dur) + L"ms y(dur)=" + std::to_wstring(yd) +
                    L" 旧口径为 1.013618（残差 2.45px@275px ⇒ 硬化成「运动在 72% 处硬停」）");
        } else {
          gate.Check(L"D53 标定（临界支）：值在 dur 处的残差 == kRestValueTol（亚像素，由 Finish 吸附）",
                std::fabs(resid - mf::Animator::kRestValueTol) <= 1e-4,
                L"dur=" + std::to_wstring(dur) + L"ms y(dur)=" + std::to_wstring(yd) +
                    L" 残差=" + std::to_wstring(resid) + L"（期望 " +
                    std::to_wstring(mf::Animator::kRestValueTol) + L" ≈0.27px @275px）");
        }
      }
      // ---- D53 ② 形状档的**可判定特征** ----
      //   ⚠ 2026-10-20（ζ 由 0.80 改为 1.0 临界阻尼）：**本组必须按 ζ 分支** ——
      //     欠阻尼支的"过冲峰值 = 1 + e^(−ζπ/√(1−ζ²))"在 ζ≥1 时不成立（√(1−ζ²)=0，除零）。
      //     临界支的正确特征是：**单调、零过冲**，且 `y(dur)` 的残差恰为 `kRestValueTol`
      //     （由 `kCritSettleExponent` 标定，见 Omega0ForDuration 的 ζ≥1 支）。
      //     仍然双向：把 ζ 调回 <1（有回弹）⇒ 峰值 > 1 且末值残差 ≈0 ⇒ 本条报红；
      //               把标定改坏（残差不在 kRestValueTol）⇒ 也报红。
      if (zeta < 1.0) {
        const double s = std::sqrt(1.0 - zeta * zeta);
        const double wantPeak = 1.0 + std::exp(-zeta * 3.14159265358979323846 / s);
        const double dur = 500.0;
        const double w0 = mf::Animator::Omega0ForDuration((int)dur, zeta);
        double peak = 0.0, peakAt = 0.0;
        for (int i = 0; i <= 4000; ++i) {
          const double ms = i * 0.25;                       // 0..1000ms
          const double v = mf::Animator::SpringValueAtScaled(ms, zeta, w0);
          if (v > peak) { peak = v; peakAt = ms; }
        }
        gate.Check(L"D53 形状档：过冲峰值 == 1 + e^(−ζπ/√(1−ζ²))（只由 ζ 决定）",
              std::fabs(peak - wantPeak) <= 1e-6,
              L"实测峰值=" + std::to_wstring(peak) + L" 理论=" + std::to_wstring(wantPeak));
        gate.Check(L"D53 形状档：过冲峰值落在契约时长的 50%~60%（动画**中段**，不再在 91% 处）",
              peakAt >= 0.50 * dur && peakAt <= 0.60 * dur,
              L"峰值@ " + std::to_wstring(peakAt) + L"ms（契约 " + std::to_wstring((int)dur) +
                  L"ms；旧口径 455ms = 91%）");
      } else {
        // 临界/过阻尼支：单调逼近 1，永不穿越 ⇒ 用"值残差"标定（D53 口径）
        const double dur = 500.0;
        const double w0 = mf::Animator::Omega0ForDuration((int)dur, zeta);
        double peak = 0.0;
        for (int i = 0; i <= 4000; ++i) {
          const double ms = i * 0.25;
          const double v = mf::Animator::SpringValueAtScaled(ms, zeta, w0);
          if (v > peak) peak = v;
        }
        gate.Check(L"D53 形状档（临界支）：全程**无过冲**（峰值 ≤1，单调逼近）", peak <= 1.0 + 1e-12,
              L"实测峰值=" + std::to_wstring(peak) + L"（>1 说明不是临界支）");
        const double resid = std::fabs(mf::Animator::SpringValueAtScaled(dur, zeta, w0) - 1.0);
        gate.Check(L"D53 形状档（临界支）：y(dur) 残差 == kRestValueTol（临界支的标定口径）",
              std::fabs(resid - mf::Animator::kRestValueTol) <= 1e-4,
              L"实测残差=" + std::to_wstring(resid) + L" 期望=" +
                  std::to_wstring(mf::Animator::kRestValueTol) +
                  L"（残差由 kCritSettleExponent 标定；≈0.27px @275px，末帧吸附不可见）");
      }
      // ---- D53 ③ 临界支（ζ ≥ 1）标定自洽：e^(−x)(1+x) == kRestValueTol ----
      {
        // ⚠ D56（KI-176）：原名 x，与外层同名（C4456 遮蔽）⇒ 改名 critX。
        const double critX = mf::Animator::kCritSettleExponent;
        const double resid = std::exp(-critX) * (1.0 + critX);
        gate.Check(L"D53 临界支标定自洽：e^(−x)(1+x) == kRestValueTol（常数与阈值单一来源）",
              std::fabs(resid - mf::Animator::kRestValueTol) <= 1e-4,
              L"x=" + std::to_wstring(critX) + L" 残差=" + std::to_wstring(resid) + L" 阈值=" +
                  std::to_wstring(mf::Animator::kRestValueTol));
      }
      struct PathCase { mf::AnimKind kind; const wchar_t* nm; double x; double want; };
      // ---- 期望值（ζ=1.0 临界阻尼，独立复算：`1 − e^(−x·k)·(1 + x·k)`，k = kCritSettleExponent）----
      //   ⚠ 2026-10-20 由 D42 的 ζ=0.80「回落穿越」改口径后**全部重算**：
      //     旧值（0.636937 / 0.980247 / 1.014182 / 1.003679 / 1.012284）对应的是"有回弹"那条曲线，
      //     现已作废 —— 不要留着当"参考值"，否则两套口径会互相污染。
      //   ⚠ 三个时长（500/360/220）共用同一组归一化值：ω₀ 随时长缩放 ⇒ y(x) 与 dur 无关。
      const PathCase cases[] = {
          {mf::AnimKind::Expand, L"展开", 0.2, 0.524122},
          {mf::AnimKind::Expand, L"展开", 0.4, 0.865497},
          {mf::AnimKind::Expand, L"展开", 0.6, 0.967743},
          {mf::AnimKind::Expand, L"展开", 0.8, 0.992871},
          {mf::AnimKind::Collapse, L"收起", 0.5, 0.933240},
          {mf::AnimKind::Page, L"翻页", 0.2, 0.524122},
          {mf::AnimKind::Page, L"翻页", 0.5, 0.933240},
      };
      for (const PathCase& c : cases) {
        double fakeNow = 0.0;
        mf::Animator a([&fakeNow]() { return fakeNow; });
        a.SetAnimationsEnabledForTest(true);
        a.Start(c.kind);
        const double dur = (double)a.durationMs();
        fakeNow = c.x * dur;      // 令 t = x
        a.AdvanceTo(fakeNow);
        const double got = a.progress();
        const std::wstring nm = std::wstring(L"真实路径 ") + c.nm + L" @ x=" +
                                std::to_wstring(c.x) + L"（Start+AdvanceTo 而非直接调求解器）";
        gate.Check(nm.c_str(), std::fabs(got - c.want) < 1e-5,
              L"实测=" + std::to_wstring(got) + L" 期望=" + std::to_wstring(c.want));
      }

      // ---- D42 → D33（2026-10-20 用户：「把弹性改小，最好是不出现抖动」）：**无可见回弹** ----
      //   ⚠ 契约已变更：原 D42 要求"存在**可辨**过冲（峰值 1.5%~2%）"，
      //     用户明确要求把弹性改小 ⇒ 现要求"**无可见**过冲（≤0.05%）"。
      //     这不是"把断言放宽"，而是**换成对另一侧的守护**（见下两条，仍是双向的）：
      //     · 若有人把 ζ 调回 0.80（回弹 1.5%）⇒ 峰值 > 1.0005 ⇒ 报红（防止静默回退到弹）；
      //     · 若有人把过冲**抹平**成硬停（例如渲染侧 p≥1 夹取，D53 修过）或曲线坏成不收敛
      //       ⇒ 峰值 < 0.9999 或 NaN ⇒ 同样报红。
      //   判据（两条，双向）：
      //     ① 峰值 ∈ [0.9999, 1.0005]（ζ=0.95 ⇒ 理论 +0.007%）
      //     ② 必然收敛：足够长时间后 |值−1| ≤ 1e-2
      {
        const double dur = 500.0;
        const double z = dsc.damping / (2.0 * std::sqrt(dsc.stiffness * dsc.mass));
        double peak = 0.0;
        double peakAt = 0.0;
        for (int i = 0; i <= 2400; ++i) {
          const double ms = i * 0.25;   // 0..600ms，0.25ms 步长（更细，避免采样错过峰顶）
          const double v = mf::Animator::SpringValueAtScaled(
              ms, z, mf::Animator::Omega0ForDuration((int)dur, z));
          if (v > peak) { peak = v; peakAt = ms; }
        }
        gate.Check(L"D33 弹簧**无可见回弹**（ζ=1.0 临界阻尼：峰值 ≤1.0005；回弹变明显即报红）",
              peak >= 0.99 && peak <= 1.0005,
              L"峰值=" + std::to_wstring(peak) + L" @ " + std::to_wstring((int)peakAt) +
                  L"ms（期望 0.99~1.0005；>1.0005 说明回弹变明显 ⇒ 弹性又被调大了；"
                  L"临界阻尼单调逼近 1，故峰值略小于 1 是正常的）");
        const double tail = mf::Animator::SpringValueAtScaled(
            3000.0, z, mf::Animator::Omega0ForDuration((int)dur, z));
        gate.Check(L"D42 弹簧必然**收敛**到终值（不振荡不止）", std::fabs(tail - 1.0) <= 1e-2,
              L"t=3000ms 值=" + std::to_wstring(tail));
      }
      // 时长分派也是产品行为（500/360/220 三条 —— 2026-10-15 D30 后的值），
      //   一并从**实例**读，避免只读常量
      {
        struct DurCase { mf::AnimKind kind; const wchar_t* nm; int want; };
        const DurCase durs[] = {{mf::AnimKind::Expand, L"展开", 500},
                                {mf::AnimKind::Collapse, L"收起", 360},
                                {mf::AnimKind::Page, L"翻页", 220}};
        for (const DurCase& d : durs) {
          mf::Animator a;
          a.SetAnimationsEnabledForTest(true);
          a.Start(d.kind);
          const std::wstring nm = std::wstring(L"时长分派（实例）") + d.nm + L" = " +
                                  std::to_wstring(d.want) + L"ms";
          gate.Check(nm.c_str(), a.durationMs() == d.want,
                L"实测=" + std::to_wstring(a.durationMs()));
        }
      }

      // ---- D58（2026-10-21 用户选定「A」）：**视觉位移判停** ----
      //   口径：每帧视觉位移 ≤0.12px（=0.0144px/ms）**且**剩余视觉距离 ≤1px 即停；dur 只作上限。
      //   为什么这样量：墙钟时长受机器负载污染，而"停在哪一帧"是**确定性**的 ——
      //   用虚拟时钟按 8.33ms（120Hz）推进，同一份代码在任何机器上停在同一帧。
      //   两条断言分别钉住（双向，都不是"永不失败"的夹具）：
      //     ① 停点落在预期窗口内：把阈值改松 ⇒ 停得早、改紧/退回 dur ⇒ 停得晚，两头都会红；
      //     ② 末帧吸附量 ≤1px：把 kRestResidualPx 去掉（只按速度停）⇒ 445px 面板上是 1.8px ⇒ 红。
      {
        const double frameMs = 1000.0 / 120.0;   // 本机刷新周期；判据不依赖它（见 vPx/ms 的口径）
        struct RangeCase {
          double range;        // 视觉行程（px）
          const wchar_t* nm;
          double lo, hi;       // 预期停点窗口（ms）
        };
        const RangeCase rs[] = {
            {180.0, L"275px 面板（行程 180px）", 400.0, 445.0},
            {350.0, L"445px 面板（行程 350px）", 435.0, 490.0},
        };
        double prevStop = 0.0;
        for (const RangeCase& rc : rs) {
          double fakeNow = 0.0;
          mf::Animator a([&fakeNow]() { return fakeNow; });
          a.SetAnimationsEnabledForTest(true);
          a.Start(mf::AnimKind::Expand, rc.range);
          const double durCap = (double)a.durationMs();   // 500：只是上限
          double stopAt = -1.0;
          // ⚠ 必须取**停止之前**那一帧的进度：`AdvanceTo` 判停时会调 `Finish()` 把进度精确置 1，
          //   若在判停后再读 `progress()`，残差恒为 0 ⇒ 这条断言会变成"永不失败的夹具"
          //   （本轮第一版就是这么写的，实测打印 0.000000px，当场识破）。
          double shown = 0.0;   // 最后一次**上屏**的进度（AdvanceTo 返回 false 时进度不更新）
          for (int i = 1; i <= 240; ++i) {   // 上限 2s，防死循环
            fakeNow = (double)i * frameMs;
            const bool changed = a.AdvanceTo(fakeNow);
            if (!a.running()) { stopAt = fakeNow; break; }
            if (changed) shown = a.progress();
          }
          const double residPx = std::fabs(shown - 1.0) * rc.range;
          gate.Check((std::wstring(L"D58 视觉判停：") + rc.nm + L" 停点落在预期窗口（dur 只是上限）").c_str(),
                stopAt >= rc.lo && stopAt <= rc.hi && stopAt < durCap,
                L"实测停点=" + std::to_wstring(stopAt) + L"ms（期望 " + std::to_wstring(rc.lo) +
                    L"~" + std::to_wstring(rc.hi) + L"，上限 dur=" + std::to_wstring(durCap) +
                    L"ms；停得早 ⇒ 阈值太松，停得晚/等于 dur ⇒ 判据退回按时间停）");
          gate.Check((std::wstring(L"D58 末帧吸附量 ≤1px：") + rc.nm).c_str(), residPx <= 1.05,
                L"实测=" + std::to_wstring(residPx) +
                    L"px（判据放宽 ⇒ 停得早、这个残差会变大 ⇒ 红。注：本曲线下"
                    L"\"速度不可辨\"与\"剩余 1px\"几乎同时到，故它对\"删掉剩余距离守卫\"不敏感）");
          // 行程越大停得越晚：这就是"按像素判停"有别于"按百分比"的地方（可见位移一致）
          if (prevStop > 0.0) {
            gate.Check(L"D58 行程越大停得越晚（同一套 px 阈值 ⇒ 两块面板停在**同样的可见位移**）",
                  stopAt > prevStop,
                  L"小行程停=" + std::to_wstring(prevStop) + L"ms，大行程停=" +
                      std::to_wstring(stopAt) + L"ms");
          }
          prevStop = stopAt;
        }
      }
    }
  }

  // ================= ⑤-d 动画开关：**默认自己播**，与系统设置解耦（2026-10-15 口径变更） =================
  // 旧契约（UI-v4 §7「降级」）：SPI_GETCLIENTAREAANIMATION=0 ⇒ 所有时长归零、直接切换状态。
  // **该契约已被用户明确否决**：「不能自己做动画效果吗，为什么非要依赖 Windows」。
  // 理由：本动画完全自研（自解 cubic-bezier + QPC 时基 + SetTimer + 自绘 + ULW 合成），
  //   不依赖系统动画设施；把无障碍偏好当硬闸门属过度耦合 —— 本机该开关为关，
  //   旧实现下挂件**永远不播动画**（用户原话"没有落地"）。
  // 新契约：**默认播放**；显式关闭走 `--no-anim`（或下面的 override）。
  gate.Row(L"\n## 动画开关（默认自己播，与系统设置解耦）");
  {
    const bool sysAnim = mf::Animator::SystemAnimationsEnabled();
    gate.Row(std::wstring(L"     本机 SPI_GETCLIENTAREAANIMATION → 动画") + (sysAnim ? L"开" : L"关") +
        L"（**仅诊断**，不再决定是否播放）");

    // ① 关键断言：**默认（未施加任何 override）必须为开**，与系统设置无关。
    //    这条在旧实现下、于本机（sysAnim=false）会**报红** —— 正是它把耦合钉死。
    {
      mf::Animator fresh;   // 全新实例 = 产品默认口径
      gate.Check(L"默认口径：动画为开（不跟随系统「动画效果」）", fresh.animationsEnabled(),
            std::wstring(L"本机系统动画=") + (sysAnim ? L"开" : L"关") +
                L" 但默认仍应为开；实测=" + (fresh.animationsEnabled() ? L"开" : L"关（回归！）"));
      // 时长必须真的是 500ms（而不是被系统设置归零）——必须有 Start 才有意义
      fresh.Start(mf::AnimKind::Expand);
      gate.Check(L"默认口径：展开时长 = 500ms（未被系统设置归零）", fresh.durationMs() == 500,
            L"durationMs=" + std::to_wstring(fresh.durationMs()) + L"（期望 500）");
      fresh.Stop();
    }

    // ② 显式关闭（= `--no-anim`）：时长必须归零且**不进入动画态**
    //    （不进动画态很重要：否则会先渲染一帧 progress=0 的空面板，用户看到一次闪空）
    widget.animatorForTest().SetAnimationsEnabledForTest(false);
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    const bool startedOff = widget.SetExpanded(true);
    gate.Check(L"显式关闭：展开时长归零", widget.animatorForTest().durationMs() == 0,
          L"durationMs=" + std::to_wstring(widget.animatorForTest().durationMs()));
    gate.Check(L"显式关闭：不进入动画态（不闪一帧空面板）", startedOff && !widget.animating(), L"");
    widget.TickAnimation();
    gate.Check(L"显式关闭：展开进度直接为终态 1.0",
          std::fabs(widget.animatorForTest().progress() - 1.0) < 1e-12,
          L"progress=" + std::to_wstring(widget.animatorForTest().progress()));
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    // ③ 显式打开：时长必须恢复（证明上面"归零"确实是开关的效果，而不是恒为 0 的死值）
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    widget.SetExpanded(true);
    gate.Check(L"显式打开：展开时长恢复 500ms（对照，证归零不是恒 0）",
          widget.animatorForTest().durationMs() == 500,
          L"durationMs=" + std::to_wstring(widget.animatorForTest().durationMs()));
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    // 回到**探针基线**（显式关闭），而不是"产品默认口径"——
    //   否则后续"静止几何"段落会在动画开着的前提下运行而失稳（见文件开头那段说明）。
    //   产品默认口径（= 播动画）已由上面 `fresh` 实例单独断言。
    widget.animatorForTest().SetAnimationsEnabledForTest(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  }

  // ================= ⑤-e DwmFlush 帧节奏对照（实测，不靠推断）=================
  // 契约（设计 §7.8 / UI-v4 §7）要求"动画期间 DwmFlush() 对齐垂直同步"。
  //   但微软文档对 DwmFlush 的定义是"阻塞到下一次 Present / 调用方排队的 **DirectX** 变更落屏"，
  //   **没有任何文档说它能给 GDI + UpdateLayeredWindow 配帧**。
  //   ⇒ 本段用"有它 / 没它"两组实测把这件事变成**数据**，而不是文档推断。
  gate.Row(L"\n## DwmFlush 帧节奏对照（实测）");
  {
    auto runWith = [&](bool flushEnabled, double* outMaxInterval, double* outMaxFrame,
                       int* outTicks) {
      widget.SetDwmFlushDisabledForTest(!flushEnabled);
      widget.animatorForTest().SetAnimationsEnabledForTest(true);
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.ResetFrameStats();
      widget.ResetFrameIntervalStats();
      widget.SetExpanded(true);
      int ticks = 0;
      while (widget.animating() && ticks < 400) {
        if (widget.TickAnimation()) ++ticks;
        Sleep(2);
      }
      *outMaxInterval = widget.maxFrameIntervalMs();
      *outMaxFrame = widget.maxFrameMs();
      *outTicks = ticks;
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    };
    double ivOn = 0, frOn = 0, ivOff = 0, frOff = 0;
    int tkOn = 0, tkOff = 0;
    runWith(true, &ivOn, &frOn, &tkOn);
    runWith(false, &ivOff, &frOff, &tkOff);
    widget.SetDwmFlushDisabledForTest(false);   // 复原产品默认（照契约调用）
    gate.Row(L"     开 DwmFlush：最大帧间隔=" + std::to_wstring((int)ivOn) + L"ms  最大帧耗时=" +
        std::to_wstring((int)frOn) + L"ms  帧数=" + std::to_wstring(tkOn));
    gate.Row(L"     关 DwmFlush：最大帧间隔=" + std::to_wstring((int)ivOff) + L"ms  最大帧耗时=" +
        std::to_wstring((int)frOff) + L"ms  帧数=" + std::to_wstring(tkOff));
    // 只断言"两组都真的跑完了动画"（不预设谁更快 —— 那正是本段要测的东西）。
    //   结论写进证据与 known-issues，而不是在这里造一个可能永远为真的断言。
    gate.Check(L"DwmFlush 对照：两组都完成了动画（数据有效）",
          tkOn >= 10 && tkOff >= 10,
          L"ticksOn=" + std::to_wstring(tkOn) + L" ticksOff=" + std::to_wstring(tkOff));
  }
}
}  // namespace mf::probe
