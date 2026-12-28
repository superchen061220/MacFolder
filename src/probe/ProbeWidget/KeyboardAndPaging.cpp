#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include <cmath>
#include "probe/ProbeWidgetPacing.h"

namespace mf::probe {
void WidgetCases::KeyboardAndPaging() {
  // ================= ⑤-b 键盘（设计 §3；原 A21） =================
  gate.Row(L"\n## 键盘（Esc / 1-9 / PageUp·PageDown / Enter）");
  {
    // 展开（瞬态完成动画，避免键盘测试被动画干扰）
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    // ★ 2026-10-14 新增（用户实测暴露）：**键盘的前置条件是窗口真的有键盘焦点**。
    //   此前这一整段全部直接调 `OnKeyDown()`，**跳过了消息路径** ⇒
    //   真机上"窗口从未被激活、收不到 WM_KEYDOWN"这件事**永远测不出来**
    //   （用户试用日志实证：键盘日志 0 条，1-9/Enter/Esc/翻页键全程无效）。
    //   教训同 KI-076：**别只测 handler，要测 handler 被真实触达的前提。**
    {
      const HWND h = widget.hwnd();
      const bool hasFocus = (GetFocus() == h);
      const bool active = (GetForegroundWindow() == h) || (GetActiveWindow() == h);
      gate.Check(L"键盘前置条件：展开后有焦点（否则 WM_KEYDOWN 永不送达）",
            hasFocus || active,
            std::wstring(L"GetFocus()==hwnd? ") + (hasFocus ? L"1" : L"0") + L" 激活=" +
                (active ? L"1" : L"0"));
      gate.Row(L"     实测：hwnd=" + std::to_wstring((uintptr_t)h) + L" focus=" +
          std::to_wstring((uintptr_t)GetFocus()) + L" fg=" +
          std::to_wstring((uintptr_t)GetForegroundWindow()));
    }

    // ★ 真实消息路径：PostMessage(WM_KEYDOWN) 走 WndProc → OnKeyDown（不是直接调函数）
    {
      const HWND h = widget.hwnd();
      const int beforeReal = widget.lastActivatedCell();
      PostMessageW(h, WM_KEYDOWN, '4', 0);
      const DWORD t0 = GetTickCount();
      while (GetTickCount() - t0 < 50) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(4);
      }
      gate.Check(L"键盘真实消息路径：WM_KEYDOWN('4') → 第 4 项",
            widget.lastActivatedCell() == 3 && beforeReal != 3,
            L"before=" + std::to_wstring(beforeReal) + L" after=" +
                std::to_wstring(widget.lastActivatedCell()));
      // Esc 走真实消息路径 → 收起
      PostMessageW(h, WM_KEYDOWN, VK_ESCAPE, 0);
      const DWORD t1 = GetTickCount();
      while (GetTickCount() - t1 < 50) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(4);
      }
      gate.Check(L"键盘真实消息路径：WM_KEYDOWN(Esc) → 收起", !widget.expanded(),
            std::wstring(L"expanded=") + (widget.expanded() ? L"1" : L"0"));
      // 复位回展开态，供后面的直接调用断言继续用
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }

    // ---- D44：**真实 WM_TIMER 路径**的动画时序（用户：「缩放动画卡顿」）----
    //   ⚠⚠ 为什么必须单列（我本轮的量测盲区，如实留痕）：
    //     探针里其它动画段落几乎全是 `while (animating()) { TickAnimation(); Sleep(1); }`
    //     —— **直接调用**，根本不经过 `WM_TIMER` / `kFramesPerWake`。
    //     于是那些段落的"平均间隔"量到的是**探针自己的 `Sleep(1)`**
    //     （而 `Sleep(1)` 会被 15.6ms 的系统定时器粒度量化），**不是产品的帧节拍**。
    //     我据此一度得出"发帧间隔 15.5ms、总时长 930ms"的结论 —— 那是**夹具假象**。
    //   ⇒ 本段用**真消息循环**驱动：`SetExpanded()` 内的 `SetTimer` → `WM_TIMER` →
    //     `TickAnimation()`，与用户点击时**完全同一条路径**。
    //     泵消息用 `PeekMessage` + `MsgWaitForMultipleObjects`（有消息就处理、没有就短等），
    //     **不用 `Sleep`** —— 否则又把自己的量化混进来。
    {
      // 先确保处于"完全展开"的稳定态
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

      auto pumpUntilIdle = [&]() -> DWORD {
        const DWORD t0 = GetTickCount();
        bool started = false;
        while (GetTickCount() - t0 < 8000) {
          MSG m{};
          if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            // ---- D57：**派发前**也要判一次"动画在跑" ----
            //   点火改用自投消息后，那一条消息的 `DispatchMessage` 可能在**返回前**就把整段
            //   动画跑完 ⇒ 只在派发后判 `animating()` 会永远为假，本夹具会空转到 8s 超时
            //   （实测 D45 三条断言由绿转红：展开时长 8515ms）。
            if (!started && widget.animating()) started = true;
            TranslateMessage(&m);
            DispatchMessageW(&m);
            if (!started && widget.animating()) started = true;
            if (started && !widget.animating()) break;
          } else {
            // 没有消息 ⇒ 等到**有消息为止**（与真实消息循环的 GetMessage 等价）。
            //   ⚠⚠ 这里**不能**用短的固定超时（我第一版用 4ms）：`MsgWaitForMultipleObjects`
            //     的超时同样受 15.6ms 定时器粒度量化 ⇒ 没消息时会实等 ~15.6ms，
            //     从而**推迟 WM_TIMER 的派发**，把夹具自己的延迟记到"最大间隔"上
            //     （实测出 38~54ms 的假尖峰，而真实路径不会）。改用 1000ms 只作兜底：
            //     正常情况下每次都是"有消息立即返回"，超时仅在动画卡死时才发生。
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 1000, QS_ALLINPUT);
            if (!started && widget.animating()) started = true;
            if (started && !widget.animating()) break;
          }
        }
        return GetTickCount() - t0;
      };

      // ① 收起（契约 360ms）② 展开（契约 500ms）—— 各跑 3 轮取**最小值**（时长）
      //   同时记录**平均发帧间隔**（取 3 轮里最好的一轮）—— 这才是"卡顿"的正主题：
      //     时长对但帧率掉到 60fps，用户看到的是"一顿一顿"；
      //     时长对且帧间隔 ≈ vsync，才是"丝滑"。
      //   ⚠ 为什么取最小值 / 最好值：实测单次会偶发尖峰。单次判据会**间歇性红**，
      //     而"间歇性红的门禁会训练人忽略红灯"（与本文件 KI-126 同源）。
      //     **结构性**回归则每一轮都差，取最好值仍会红 —— 实测锁帧/按帧数循环时恒为 16.7ms。
      DWORD expandMin = 0xFFFFFFFFu, collapseMin = 0xFFFFFFFFu;
      double bestAvgIntervalMs = 1e9;
      // ---- D54：逐帧分布的度量（"平均"量不出抖动 —— 见 EvalPacing 的说明）----
      //   取"最好的一轮"：与上面时长/平均间隔同一个纪律 —— 实测单次会偶发尖峰，
      //   单次判据会**间歇性红**，而间歇性红的门禁会训练人忽略红灯。
      //   结构性回归（回到 WM_TIMER 节拍）每一轮都差 ⇒ 取最好值仍会红（门禁 0 已证）。
      PacingMetrics bestExpand{}, bestCollapse{};
      double bestExpandScore = 1e9, bestCollapseScore = 1e9;   // 分数 = 抖动率，越小越好
      const double vsyncMs = FolderWindow::CompositionRefreshPeriodMsForTest();
      // ---- D54：3 轮**合并**统计（不用"最好的一轮"）----
      //   为什么合并：抖动是**稀疏事件**（安静机器上旧节拍每次动画只有 1~3 个长间隔，甚至 0 个
      //   —— 门禁 0 实测破坏版有一轮 0%）。取"最好的一轮"等于主动把稀疏信号丢掉，判据会间歇性失守。
      //   合并 3 轮（≈150 个样本）既保留全部信号、又被摊薄 ⇒ 阈值可以稳。
      int movExp = 0, judExp = 0, movCol = 0, judCol = 0;
      double xMeanExp = 0.0, xMeanCol = 0.0;
      int xNExp = 0, xNCol = 0;
      int maxWakeDrives = 0;
      for (int rep = 0; rep < 3; ++rep) {
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        widget.ResetFrameStats();          // 让 framesInWindow 只统计本轮
        widget.SetExpanded(true);
        const DWORD e = pumpUntilIdle();
        const int eFrames = (int)widget.framesInWindow();   // D56（KI-176）：显式收窄，消 C4244
        if (e < expandMin) expandMin = e;
        if (eFrames > 0) {
          const double avg = (double)e / (double)eFrames;
          if (avg < bestAvgIntervalMs) bestAvgIntervalMs = avg;
        }
        const PacingMetrics me = EvalPacing(widget, vsyncMs);
        gate.Row(L"     [D54] 展开第 " + std::to_wstring(rep + 1) + L" 轮：" + PacingStr(me) +
            L" 节拍源=WM_TIMER×" + std::to_wstring(widget.timerWakeDrivesForTest()));
        DumpPacingTrace(dir, L"d54-trace-expand-" + std::to_wstring(rep + 1) + L".txt", widget);
        if (JudderRate(me) < bestExpandScore) { bestExpandScore = JudderRate(me); bestExpand = me; }
        movExp += me.moving; judExp += me.judder;
        xMeanExp += me.intervalMean * (double)(me.frames - 1); xNExp += (me.frames - 1);
        const int wakeExp = widget.timerWakeDrivesForTest();
        if (wakeExp > maxWakeDrives) maxWakeDrives = wakeExp;
        widget.SetExpanded(false);
        const DWORD c = pumpUntilIdle();
        if (c < collapseMin) collapseMin = c;
        const PacingMetrics mc = EvalPacing(widget, vsyncMs);
        gate.Row(L"     [D54] 收起第 " + std::to_wstring(rep + 1) + L" 轮：" + PacingStr(mc) +
            L" 节拍源=WM_TIMER×" + std::to_wstring(widget.timerWakeDrivesForTest()));
        DumpPacingTrace(dir, L"d54-trace-collapse-" + std::to_wstring(rep + 1) + L".txt", widget);
        if (JudderRate(mc) < bestCollapseScore) {
          bestCollapseScore = JudderRate(mc);
          bestCollapse = mc;
        }
        movCol += mc.moving; judCol += mc.judder;
        xMeanCol += mc.intervalMean * (double)(mc.frames - 1); xNCol += (mc.frames - 1);
        const int wakeCol = widget.timerWakeDrivesForTest();
        if (wakeCol > maxWakeDrives) maxWakeDrives = wakeCol;
      }
      gate.Row(L"     真实 WM_TIMER 路径（3 轮取最优）：展开=" + std::to_wstring(expandMin) +
          L"ms（契约 500ms）· 收起=" + std::to_wstring(collapseMin) + L"ms（契约 360ms）"
          L" · 最佳平均发帧间隔=" + std::to_wstring((int)(bestAvgIntervalMs * 10) / 10.0) + L"ms");
      gate.Row(L"     [D54] DWM 合成刷新周期=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) +
          L"ms（本机 120Hz ⇒ 8.33ms；判据全部以它为基准，不写死刷新率）");
      // ---- 改动（D45）：上界按契约收紧到 ±25% ----
      //   取消锁帧后时长**就是契约**（实测展开 500 / 收起 360ms），不再有"锁帧导致收起慢 39%"。
      //   上界取契约 ×1.25 ⇒ 收起 450ms：**能抓住"重新锁成 60 帧"**（那会让收起回到 ~500ms）。
      // ---- D58：上下界都收紧了（原来只有上界 625/450）----
      //   为什么必须收紧上界：D58 让"真实路径"提前结束（视觉判停），但**只有真实路径**会
      //   传视觉行程；若哪天 `SetVisualRangePx` 漏调（本轮就踩过一次 —— 行程算成 0 静默退回
      //   dur 判据，展开 516ms 一点没变），只看 ≤625 是**抓不到**的 ⇒ 上界必须落在
      //   "新判据 ≈437ms" 与 "退回按时间停 ≈516ms" 之间。
      //   加下界：防"阈值被调松/行程算成 10 倍"导致动画几乎立刻结束（那也是门禁该抓的回归）。
      gate.Check(L"D45/D58 真实路径展开时长：437ms 量级（下界 380 / 上界 495；退回按时间停 ≈516ms 会红）",
            expandMin >= 380 && expandMin <= 495,
            L"实测最小=" + std::to_wstring(expandMin) + L"ms（上界 495 用来抓\"行程漏传 ⇒ 退回 dur\"）");
      gate.Check(L"D45/D58 真实路径收起时长：328ms 量级（下界 280 / 上界 352；退回按时间停 ≈375ms 会红）",
            collapseMin >= 280 && collapseMin <= 352,
            L"实测最小=" + std::to_wstring(collapseMin) + L"ms 契约上限=360ms");
      // ---- D45：**发帧节拍**断言（"卡顿"的正主题）----
      //   实测两态（本机 120Hz，单帧 ~9.3ms）：
      //     · 正常（时间预算循环）：平均间隔 **10.0~10.4ms**（≈96~100fps）
      //     · 回归（按帧数循环 / 一唤醒一帧被 15.6ms 粒度卡住）：恒为 **16.7ms**（60fps）
      //   ⇒ 阈值取 **14ms**：落在两态之间，两侧余量 ≥1.2x。
      //   ⚠ 判据用**平均**间隔而不是**最大**间隔：实测每段动画末尾会有一个 30~50ms 的尖峰，
      //     但它发生在 progress 已到 1.01（画面已视觉静止）之后 ⇒ **不可见**，
      //     拿它当判据只会制造间歇性红灯。平均间隔才对应"可见期间是否连续"。
      gate.Check(L"D45 真实路径平均发帧间隔 ≤ 14ms（≈≥70fps；卡在 60fps 时会 ~16.7ms）",
            bestAvgIntervalMs <= 14.0,
            L"实测最佳平均间隔=" + std::to_wstring(bestAvgIntervalMs) + L"ms 上界=14ms"
            L"（按帧数循环的回归实测恒 16.7ms）");
      // ⚠ 曾经想再加一条"下界"（防 kFramesPerWake 过大导致多帧一次冲完），
      //   但**门禁 0 实测否证了它**：把 k 置 8 后时长仍 ~500ms（因为 `DwmFlush` 对
      //   **每一次**调用都按 vsync 阻塞 ⇒ 总时长 = 帧数 × 8.3ms，与 k 无关）。
      //   ⇒ 那条下界**永远不会失败**，属"永不失败的夹具"（与永绿门禁同样危险），故**不加**。
      //     本条留痕以免后人再补一条无效断言。
      //
      // ================= D54（2026-10-16 用户：「让它每一帧都能平滑过渡」）=================
      // 上面那条"平均间隔 ≤14ms"**不敏感**：它正是被 10.0~10.4ms 的差拍节拍一路绿灯放过的判据
      //   （平均 10ms 既不超 14ms，也掩盖了"每 ~5 帧被显示两个刷新周期"）。
      //   本轮补的判据分**两层**（口径的两次修正见 EvalPacing 的头部说明）：
      //     ① **确定性·节拍源**：动画期间"WM_TIMER 唤醒时动画仍在跑"的次数。
      //        自走循环=**1**（进入循环即摘表）；旧节拍=每次唤醒都算 ⇒ **20+**。与机器负载无关。
      //     ② **统计性·抖动率**（3 轮**合并**）：「间隔 > 1.5×刷新周期」∧「该间隔内位移 ≥0.41px」
      //        的样本占可见运动样本的比例。修后实测 **0%**；旧节拍实测 **~5%**（单轮有时 0%，
      //        所以必须合并 3 轮 —— 取"最好的一轮"会把稀疏信号丢掉，判据会间歇性失守，门禁 0 实测）。
      //   ⇒ 阈值：节拍源 ≤2 次；合并抖动率 ≤3%（两侧余量 ~1.7x，且确定性判据兜底）。
      const double pooledJudExp = (movExp > 0) ? (double)judExp / (double)movExp : -1.0;
      const double pooledJudCol = (movCol > 0) ? (double)judCol / (double)movCol : -1.0;
      const double pooledMeanExp = (xNExp > 0) ? xMeanExp / (double)xNExp : 0.0;
      const double pooledMeanCol = (xNCol > 0) ? xMeanCol / (double)xNCol : 0.0;
      gate.Row(L"     [D54] 3 轮合并：展开 抖动=" + std::to_wstring(judExp) + L"/" +
          std::to_wstring(movExp) + L"（" + std::to_wstring((int)(pooledJudExp * 1000) / 10.0) +
          L"%）间隔均值=" + std::to_wstring((int)(pooledMeanExp * 100) / 100.0) + L"ms（" +
          std::to_wstring((int)(pooledMeanExp / (vsyncMs > 0 ? vsyncMs : 1.0) * 100) / 100.0) +
          L"×刷新）· 收起 抖动=" + std::to_wstring(judCol) + L"/" + std::to_wstring(movCol) +
          L"（" + std::to_wstring((int)(pooledJudCol * 1000) / 10.0) + L"%）间隔均值=" +
          std::to_wstring((int)(pooledMeanCol * 100) / 100.0) + L"ms（" +
          std::to_wstring((int)(pooledMeanCol / (vsyncMs > 0 ? vsyncMs : 1.0) * 100) / 100.0) +
          L"×刷新）");
      // 前置 1：刷新周期取到了（否则"几个刷新周期"没有基准）；前置 2：样本够（否则比例是 0/0）
      gate.Check(L"D54 前置：取到 DWM 合成刷新周期（节拍判据的基准；失败则判据无意义）",
            vsyncMs > 0.0,
            L"实测刷新周期=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) + L"ms");
      gate.Check(L"D54 前置：3 轮各采到足够逐帧样本（展开 ≥30 / 收起 ≥20 个间隔，且各有可见运动样本）",
            bestExpand.frames >= 31 && bestCollapse.frames >= 21 && movExp >= 60 && movCol >= 45,
            L"展开样本=" + std::to_wstring(bestExpand.frames) + L"（可见运动 " +
            std::to_wstring(movExp) + L"）收起样本=" + std::to_wstring(bestCollapse.frames) +
            L"（可见运动 " + std::to_wstring(movCol) + L"）");
      // ---- D54-①：**节拍源**（确定性主判据）----
      gate.Check(L"D54 节拍源：动画期间由 WM_TIMER 驱动的次数 ≤2（自走循环=1；旧节拍=20+）",
            maxWakeDrives <= 2,
            L"实测最多=" + std::to_wstring(maxWakeDrives) +
            L" 次（旧节拍在 500ms/8.33ms 下约 20~25 次；>2 即说明节拍又回到定时器手上）");
      // ---- D54-②：**抖动率**（统计性判据，3 轮合并）----
      //   物理含义：画面在明显移动时"停发"了 ⇒ 上一张被显示 ≥2 个刷新周期 = 用户看到的一次"顿"。
      //   ⚠ 口径为什么不是"长间隔占比"：长间隔里有**合法停顿**（过冲顶点速度≈0、收尾每帧位移
      //     <0.5px 时 `AdvanceTo` 按契约"无实质变化不重绘"）—— 把它们算成抖动会让**修好的版本
      //     自己也红**（本轮真实踩过，见 EvalPacing 头部的坑②与逐帧 trace）。
      gate.Check(L"D54 平滑度：展开 3 轮合并抖动率 ≤3%（旧节拍实测 ~5%）",
            pooledJudExp >= 0.0 && pooledJudExp <= 0.03,
            L"展开实测=" + std::to_wstring((int)(pooledJudExp * 1000) / 10.0) + L"%（抖动 " +
            std::to_wstring(judExp) + L"/可见运动 " + std::to_wstring(movExp) + L"）上界=3%");
      gate.Check(L"D54 平滑度：收起 3 轮合并抖动率 ≤3%（旧节拍实测 ~5%）",
            pooledJudCol >= 0.0 && pooledJudCol <= 0.03,
            L"收起实测=" + std::to_wstring((int)(pooledJudCol * 1000) / 10.0) + L"%（抖动 " +
            std::to_wstring(judCol) + L"/可见运动 " + std::to_wstring(movCol) + L"）上界=3%");
      // ---- D54-③：可见运动样本的间隔中位数 ≈ 1 个刷新周期（守 D45 那类回归）----
      //   它**不**判别 D54 这次的差拍（差拍下中位数也是 8.4ms —— 因为唤醒内那两帧本来就挨着），
      //   它挡的是"帧率被锁 60fps / 一唤醒一帧"（中位数会变成 2.0×）。断言名里写明这一点。
      gate.Check(L"D54 粗判据：展开发帧间隔中位数 ≤1.15×刷新周期（守锁帧回归，不判别差拍）",
            vsyncMs > 0.0 && bestExpand.movingMedian > 0.0 &&
                bestExpand.movingMedian <= 1.15 * vsyncMs,
            L"实测中位=" + std::to_wstring((int)(bestExpand.movingMedian * 100) / 100.0) +
            L"ms vsync=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) + L"ms（锁 60fps 时 ≈2.0×）");
      gate.Check(L"D54 粗判据：收起发帧间隔中位数 ≤1.15×刷新周期（守锁帧回归，不判别差拍）",
            vsyncMs > 0.0 && bestCollapse.movingMedian > 0.0 &&
                bestCollapse.movingMedian <= 1.15 * vsyncMs,
            L"实测中位=" + std::to_wstring((int)(bestCollapse.movingMedian * 100) / 100.0) +
            L"ms vsync=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) + L"ms");
      // ---- D54-④：位移比只作**粗判据**（实测它对本轮问题不敏感：位移比里混着弹簧自身的
      //   加速曲线，修前 1.52~1.79 / 修后 1.26~1.75 重叠）。留一条宽松上界挡"三周期级"的粗暴卡顿。----
      gate.Check(L"D54 粗判据：展开相邻帧位移比 P90 ≤2.5（只挡粗卡顿；主判据是节拍源+抖动率）",
            bestExpand.stepP90 <= 2.5,
            L"实测 P90=" + std::to_wstring((int)(bestExpand.stepP90 * 100) / 100.0) +
            L" 中位=" + std::to_wstring((int)(bestExpand.stepMedian * 100) / 100.0) + L" 上界=2.5");
      // 复位：供后续段落继续用（后续多为直接调用驱动）
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }

    widget.OnKeyDown('3');
    gate.Check(L"键盘 3 → 启动当前页第 3 项", widget.lastActivatedCell() == 2,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    widget.OnKeyDown(VK_RETURN);    gate.Check(L"Enter → 启动聚焦项", widget.lastActivatedCell() == 2,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    widget.OnKeyDown('9');
    gate.Check(L"键盘 9 → 当前页第 9 项", widget.lastActivatedCell() == 8,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    // 9 键之外的键不得触发启动
    const int before = widget.lastActivatedCell();
    widget.OnKeyDown('A');
    widget.OnKeyDown(VK_TAB);
    gate.Check(L"非 1-9/Enter 键不触发启动", widget.lastActivatedCell() == before,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    // 翻页键：只有 1 页时应无变化（不越界）
    const int pg = widget.page();
    widget.OnKeyDown(VK_NEXT);
    widget.OnKeyDown(VK_PRIOR);
    gate.Check(L"单页时翻页键不改变页", widget.page() == pg, L"page=" + std::to_wstring(widget.page()));
    // Esc 收起
    widget.OnKeyDown(VK_ESCAPE);
    gate.Check(L"Esc → 收起", !widget.expanded(), L"expanded=0");
  }

  // ================= ⑥ 越界翻页 =================
  gate.Row(L"\n## 翻页收窄");
  {
    // 21 项 @5×4 → 2 页
    std::vector<mf::FolderWindow::Item> many;
    for (int i = 0; i < 21; ++i) {
      mf::FolderWindow::Item it;
      it.name = L"条目 " + std::to_wstring(i);
      it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
      many.push_back(it);
    }
    widget.SetGrid(mf::GridSpec{5, 4});
    widget.SetItems(std::move(many));
    widget.RelayoutAndRedraw();
    gate.Check(L"21 项 @5x4 → pageCount=2", widget.pageCount() == 2, L"pageCount=" + std::to_wstring(widget.pageCount()));
    // 同样纪律：先执行、再断言（SetPage 有副作用，不能和 page() 混在同一个表达式里）
    const bool movedToEnd = widget.SetPage(99);
    const int pEnd = widget.page();
    gate.Check(L"翻到越界页被收窄", movedToEnd && pEnd == 1, L"page=" + std::to_wstring(pEnd));
    const bool movedTo0 = widget.SetPage(0);
    const int p0 = widget.page();
    gate.Check(L"翻回第 0 页", movedTo0 && p0 == 0, L"page=" + std::to_wstring(p0));
    gate.Check(L"越界翻页后 itemsOnPage 仍 = 20",
          widget.layout().itemsOnPage == 20, L"itemsOnPage=" + std::to_wstring(widget.layout().itemsOnPage));
    // 满页 → 只有一项的末页，既要画出离场页，也不能整块玻璃渐隐。
    auto& clock = widget.animatorForTest();
    const bool enabled = clock.animationsEnabled();
    clock.SetAnimationsEnabledForTest(false);
    clock.Stop();
    widget.SetExpanded(true);
    widget.RelayoutAndRedraw();
    widget.SeedBackdropForTest();
    RenderSurface start, mid, end, reverse;
    clock.SetAnimationsEnabledForTest(true);
    widget.SetPage(1);
    const bool rendered = widget.RenderToSurface(0.0, &start) &&
                          widget.RenderToSurface(0.5, &mid) &&
                          widget.RenderToSurface(1.0, &end);
    gate.Check(L"翻页：起点、中点、终点画布固定且内容变化",
               rendered && start.w == mid.w && start.h == mid.h && mid.w == end.w &&
               mid.h == end.h && start.bgra != mid.bgra && mid.bgra != end.bgra, L"");
    clock.AdvanceTo(clock.Now() + 55.0);
    const double pos = clock.progress();
    const bool sampled = widget.RenderToSurface(pos, &mid);
    widget.SetPage(0);
    gate.Check(L"翻页：途中折返首帧与前一帧像素连续",
               sampled && pos > 0 && pos < 1 && widget.RenderToSurface(0.0, &reverse) &&
               mid.bgra == reverse.bgra, L"pos=" + std::to_wstring(pos));
    clock.Stop();
    widget.ClearBackdropForTest();
    clock.SetAnimationsEnabledForTest(false);
    widget.SetExpanded(false);
    clock.SetAnimationsEnabledForTest(enabled);
  }
}
}  // namespace mf::probe
