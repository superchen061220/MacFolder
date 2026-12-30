#pragma once
#include <windows.h>

namespace mf::folder_detail {
// 动画帧定时器（设计 §7.8：只在动画期间存在）
inline constexpr UINT_PTR kAnimTimerId = 0x4D46;   // 'MF'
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
inline constexpr UINT kAnimKickMsg = WM_APP + 11;   // WM_APP+10 已被"首绘"占用，取 +11
inline constexpr UINT kBackdropMsg = WM_APP + 12;   // B7a-2：抓帧线程 → UI 线程（背板有新帧）
// 折射强度滑块的**去抖定时器**（B7a-2 C，2026-10-22）：
//   设置面板的滑块每移动一像素就写一次 config；若每次都重订阅抓帧，会连续触发帧泵/材质重建。
//   改为 250ms 合并：最后一次改动落定后才重建位移场。
inline constexpr UINT_PTR kGlassTimerId = 0x4D48;   // 'MH'
// B7b-3（F7）：运行中指示点的轮询定时器（只展开期间存在；收起即 KillTimer）。
//   2s 是 UI-v8 §11.2 的定稿值：足够「点了启动马上看到点」，又不至于让 EnumProcesses 变成常态功耗。
inline constexpr UINT_PTR kProcessPollTimerId = 0x4D49;   // 'MI'
// D77e（2026-10-26）：预热**延后一拍**的一次性定时器。
//   为什么：冷启动的第一次全屏 PrintWindow 要 46–84ms，而窗口刚建好就预热会与
//   "用户立刻点开"（探针就是立刻展开）的动画并行 ⇒ 展开帧数 24 → 17~19（实测）。
//   延后 350ms：真实用户点不了这么快，探针也不会再撞上。
inline constexpr UINT_PTR kPrewarmTimerId = 0x4D4A;   // 'MJ'
inline constexpr UINT_PTR kMicroAnimTimerId = 0x4D4B; // 'MK'（悬停渐入/按压回弹/随动高光微动画，收敛即停表）
inline constexpr UINT_PTR kDropHoverExpandTimerId = 0x4D4D; // 折叠态拖入悬停自动展开
inline constexpr UINT_PTR kDragEdgePageTimerId = 0x4D4E;    // 拖拽贴近面板左右缘自动翻页
inline constexpr UINT kPrewarmDelayMs = 350;
inline constexpr UINT kProcessPollMs = 2000;
inline constexpr UINT kMicroAnimMs = 16;
inline constexpr UINT kDropHoverExpandMs = 500;
inline constexpr UINT kDragEdgePageMs = 450;
// ---- B7b-3b/3c（2026-10-28）：气泡的两个一次性定时器 ----
//   id 定义在头文件（与 kNameTipDelayMs 一起）：`--test-widget` 要**投递同一条 WM_TIMER**
//   走真实分支（探针里的悬停是合成的，等真定时器的 600ms 会先被 WM_MOUSELEAVE 清掉 hover）。
// 动画帧定时器的**请求**间隔（ms）。见 SetExpanded 处的长注释：请求 1ms 是为了绕开
//   "16ms 被量化成两个 15.6ms 粒度周期 ⇒ 实际 ~31ms"这个坑；真正的节拍由粒度给出。
inline constexpr UINT kAnimTimerMs = 1;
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

POINT ClampAnchorToWorkArea(POINT pos, int iconPx, const RECT& work);
POINT SnapThenClamp(POINT want, int iconPx, const RECT& work);
}  // namespace mf::folder_detail
