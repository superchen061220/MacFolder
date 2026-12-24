#pragma once
#include <string>

namespace mf {
class FolderWindow;
namespace probe {
// ================= D54：把逐帧样本折成"用户看得见的平滑度" =================
// 为什么要专门做这一步（D52 的教训，已写进 known-issues §46 的更正段）：
//   上一轮拿"逐帧进度增量 dprog 在 0.005~0.082（16 倍）之间摆动"当抖动证据 —— 那条**证不了**
//   抖动：弹簧自身就有加速曲线，**即使完美匀速 120Hz 发帧**，dprog 摆幅也有 81×（起点速度≈0）。
//   平均间隔同样不行：均匀 10.4ms 与"8.2/11.8 乱跳"的平均值可以一样。
//
// ⚠⚠ 主判据的口径是本轮**踩了两次坑**才定下来的，两步都留痕：
//   坑①（假判据）：先用 `DwmGetCompositionTimingInfo().cRefresh` 的差值当"上屏保持帧数"。
//      **门禁 0 的反向破坏下它恒为 1、断言全绿** ⇒ 假判据。独立探针查明：cRefresh 是**按需合成**
//      计数、不是 vblank 计数（桌面静止 300ms 只涨 1）。证据 tools/recheck/d54-composition-counter.cpp。
//   坑②（把合法停顿算成抖动）：改用"间隔 > 1.5 个刷新周期"当抖动后，**修好的版本自己也红了**。
//      落盘逐帧 trace 一查就清楚（`DumpPacingTrace` + d54-analyze-traces.py）：
//      那些长间隔**全在画面本来就不动的地方** —— 过冲顶点（progress≈1.0145，速度≈0）与
//      收尾沉降（progress≈1.0000~1.0015，每帧位移 < 0.5px，`AdvanceTo` 按契约"无实质变化不重绘"）。
//      ⇒ "长间隔"本身不是抖动，**"长间隔 ∧ 画面确实在动"**才是。
//   **现在的主判据**：`judderRate` = （间隔 > 1.5×刷新周期 **且** 该间隔内位移 ≥ 可见阈值）的
//      样本占"可见运动样本"的比例。物理含义：画面在明显移动时停发了一帧 ⇒ 上一张被显示
//      ≥2 个刷新周期 ⇒ 用户看到的一次"顿"。
//      修后实测 **0%**；退回 WM_TIMER 节拍实测 **≥8%**（双向数据见 D54-gate-proof-*.log）。
//   副判据（守 D45 那类回归，不判别 D54）：可见运动样本的**间隔中位数 ≤ 1.15×刷新周期**
//      —— 它挡的是"帧率被锁在 60fps / 一唤醒一帧"（那会让中位数变成 2.0×）。
//   诊断量（不判红）：位移比中位/P90（实测它对本轮问题不敏感，因为混着弹簧自身加速曲线）。
struct PacingMetrics {
  int frames = 0;
  double intervalMean = 0.0;
  double intervalMedian = 0.0;
  double intervalP90 = 0.0;
  int moving = 0;        // "可见运动"间隔数（位移 ≥ kVisibleStep）
  int judder = 0;        // 其中间隔 > 1.5×刷新周期的个数（= 判为抖动）
  int pause = 0;         // 长间隔但位移亚像素的个数（= 合法停顿：过冲顶点/收尾沉降）
  double movingMedian = 0.0;   // 可见运动样本的间隔中位数
  double stepMedian = 0.0;
  double stepP90 = 0.0;
};

PacingMetrics EvalPacing(const FolderWindow& w, double vsyncMs);
double JudderRate(const PacingMetrics& m);
std::wstring PacingStr(const PacingMetrics& m);
void DumpPacingTrace(const std::wstring& dir, const std::wstring& name, const FolderWindow& w);
}  // namespace probe

}  // namespace mf
