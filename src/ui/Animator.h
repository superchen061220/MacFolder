#pragma once
// MacFolder · ui/Animator.h
// B4 切片 4：展开/收起/翻页的时间驱动动画。
//
// 规格（设计-v6 §4 与 **UI-v6 §7**）：
//   · 展开 **500ms** `cubic-bezier(.4,0,.2,1)`、收起 **360ms** `cubic-bezier(.4,0,.6,1)`、
//     翻页 220ms `ease-out`；
//     ⚠ **2026-10-15 契约变更（D30；UI-v5 §7 → v6）**：用户要求「做一个缓慢缩放的过渡效果」。
//       旧值 300ms + `(.16,1,.3,1)` 实测在 **t=100ms 就走完 90%**（那条曲线初速 dy/dx=6.25）⇒
//       观感是"弹开"而非"缓慢"；**只拉长时长无效**（450ms + 同曲线时 t=100ms 仍走 79%）。
//       新值实测进度：t=100ms 13% / 200ms 61% / 300ms 88% / 500ms 100%。
//       依据：`tools/recheck/mock-transition-timing.py` +
//       `docs/evidence/ANIM-transition-timing-mock-20261015.png`（改码前的用户确认件）。
//   · 展开动画属性：透明度 0→1、缩放 0.92→1、位置由锚点生长；
//   · 帧对齐 `DwmFlush()`（本类不调，由调用方在取帧后调）；
//   · **动画结束后停止计时器**（设计 §7.8：SetTimer 只在动画期间存在）；
//   · 降级：系统「显示动画」关闭（`SPI_GETCLIENTAREAANIMATION`=0）→ 时长归零、直接落终态。
//     ⚠ 该降级口径**已被用户否决**（2026-10-15 D27）：现为"默认自己播"，显式关闭走 `--no-anim`。
//
// ⚠ 2026-10-14 修正（**此前实现是错的，不只是"近似"**）：
//   规格给的是 CSS 的 `cubic-bezier(x1,y1,x2,y2)`，它的语义是
//   **「给定时间进度 x，求曲线上 x 处的 y」**；而旧实现写的 `1-(1-t)^3` 是**该曲线的 y(t) 参数式**
//   （因为 y1=y2=1 时 y(t)=1-(1-t)^3 恰好等价）。两者**不是同一个函数** ——
//   旧实现把参数 t 当成了时间 x，于是整段动画快了最多 **0.2658** 进度（≈80ms/300ms，出现在 x≈0.18）。
//   ⇒ 必须对 x 做反解（牛顿迭代 + 二分兜底），不能用多项式凑。
//
// 另外两条实测结论（来自调研，用于防止再次误改）：
//   · 旧展开曲线 `cubic-bezier(.16,1,.3,1)` **单调、无过冲**（y 最大值恰为 1.000000）——
//     它不是"有回弹的弹簧"，"近似弹簧"是措辞不严谨；其"弹簧感"来自初速 dy/dx=1/0.16=6.25。
//     （新曲线 `(.4,0,.2,1)` 同样单调无过冲，探针仍以"无过冲"断言钉住。）
//   · 因此**不需要**引入弹簧积分器。
//
// 两个刻意的设计（为了"可判定"）：
//   ① **时钟注入**：默认 QueryPerformanceCounter；探针可注入虚拟时钟按固定步长推进 ——
//      于是"≥95% 帧 ≤16.7ms""P99 ≤20ms""动画恰好 300ms 结束"这些结论**不依赖机器负载**，
//      每次跑都一致（本项目一贯的探针可判定原则）。
//   ② **进度与"该不该重绘"分离**：`Advance()` 只推进状态并返回"本帧是否改变画面"；
//      "静止零重绘"由调用方据此决定要不要调渲染 —— 断言时就能分别验证
//      "动画中持续出帧"与"结束后一帧不多"。

#include <windows.h>

#include <cstdint>
#include <functional>

namespace mf {

enum class AnimKind { None, Expand, Collapse, Page };

class Animator {
 public:
  // 单调时钟（ms）；默认用 QueryPerformanceCounter
  using Clock = std::function<double()>;

  Animator() = default;
  explicit Animator(Clock c) : clock_(std::move(c)) {}

  void SetClock(Clock c) { clock_ = std::move(c); }
  double Now() const;

  // 启动一段动画（同型动画进行中重复调用：只改方向，不重置时钟）
  void Start(AnimKind kind);
  void Stop();

  bool running() const { return running_; }
  AnimKind kind() const { return kind_; }
  double progress() const { return progress_; }   // 0..1（未运行时为 1）
  int durationMs() const;

  // 推进到"当前时刻"；返回**本帧画面是否改变**（false = 不该重绘）
  bool Advance();
  // 供探针：用显式时间戳推进（虚拟时钟）
  bool AdvanceTo(double nowMs);

  // ---- D35（2026-10-16 用户：「把缩小和放大的动画都锁定 60 帧」）----
  //   **帧数锁定**：展开/收起都恰好推进 kFrameLockCount 帧，进度按"第几帧/总帧数"给出，
  //   而不是按墙上时间。为什么这样更稳（用户的上一条诉求是"帧率不稳定、不流畅"）：
  //     · 时间驱动下，某一帧慢了就只能"跳过一部分进度"⇒ 观感上丢帧、顿一下；
  //     · 帧数驱动下，**每帧都是完整的一步**，动画永远走满 60 步；
  //       若机器忙，总时长会变长，但**画面序列完全一致**（可复现，也能被断言钉死）。
  //   进度曲线不变：still 取 `Ease(frameIndex / totalFrames)`，所以"先缓后匀"的手感保持。
  static constexpr int kFrameLockCount = 60;
  // 推进一帧（帧数锁定路径）。返回本帧画面是否改变；最后一帧返回 true 并落终态。
  bool AdvanceFrame();
  // 当前帧序号（0..kFrameLockCount）；未运行为 kFrameLockCount。
  int frameIndex() const { return frameIndex_; }

  // ---- 缓动（2026-10-14 修正：真正的 CSS cubic-bezier 求值）----
  // Ease：按**当前动画类型**取曲线（展开/收起/翻页各自一条，见 UI-v4 §7 表）。
  //   注意它**不是纯函数**（依赖 kind_），探针要验"某条曲线本身"请用 EaseWith。
  double Ease(double t) const;
  // 对指定控制点求值：x = 时间进度 → 返回 y。这是 CSS `cubic-bezier(x1,y1,x2,y2)` 的语义。
  static double EaseWith(double x, double x1, double y1, double x2, double y2);
  // 系统「显示动画」总开关（`SPI_GETCLIENTAREAANIMATION`）。
  //   ⚠ 2026-10-15：**只作诊断用途**，不再参与"要不要播动画"的决策。
  //   本挂件动画完全自研（自解 cubic-bezier + QPC 时基 + SetTimer + 自绘 + ULW 合成），
  //   不依赖系统动画设施；旧实现把它当硬闸门 ⇒ 该开关为关的机器**永远不播动画**
  //   （本机即是，用户原话"没有落地"）。现默认自行播放，显式关闭走 `--no-anim`。
  static bool SystemAnimationsEnabled();
  void SetAnimationsEnabledForTest(bool on);
  // 恢复"默认口径"（= 播动画）。探针用完 override 后必须调它，
  //   否则会把强制状态泄漏给后续段落 —— 旧实现这里传"系统值"，
  //   而新默认是"开"，两者已不同，必须显式复位。
  void ResetAnimationsEnabledOverride() { animEnabledOverride_ = -1; }
  bool animationsEnabled() const;

 private:
  void Finish();

  Clock clock_;
  AnimKind kind_ = AnimKind::None;
  bool running_ = false;
  double startMs_ = 0.0;
  double progress_ = 1.0;
  // Start 时缓存的有效时长（避免 AdvanceTo 每帧查一次 SPI_GETCLIENTAREAANIMATION）
  int durMs_ = 0;
  // D35：帧数锁定路径的当前帧序号（0..kFrameLockCount）
  int frameIndex_ = kFrameLockCount;
  // 动画总开关：-1 = 未指定（跟系统）、0 = 强制关、1 = 强制开（探针用）
  int animEnabledOverride_ = -1;
};

}  // namespace mf
