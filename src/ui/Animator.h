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

  // ---- D45（2026-10-16 用户：「不锁帧率了」）**帧数锁定已整体移除** ----
  //   D35 曾在此提供 `kFrameLockCount = 60` / `AdvanceFrame()` / `frameIndex()`：
  //   展开与收起都恰好推进 60 帧，进度 = `Ease(帧号/60)`，与墙钟无关。
  //
  //   **为什么移除（实测证据，见 known-issues §39 KI-149/KI-152）**：
  //     两者**时长契约不同**（展开 500ms / 收起 360ms），而本机 120Hz ⇒ 60 帧 = 500ms：
  //       · 展开 60 帧 = 500ms **恰好**合契约（故该缺陷长期未暴露）；
  //       · 收起 60 帧 = 500ms，契约却是 **360ms** ⇒ **构造上慢 39%**（实测 531~600ms）。
  //     "锁 60 帧"与"收起 360ms"在 120Hz 上**物理不可兼得**（360ms 最多显示 43 帧）。
  //   **现在的口径**：只有一条驱动路径 `Advance()/AdvanceTo()` —— 弹簧按 `durMs_` 标定 ω₀、
  //     由**几何静止判据**决定何时停 ⇒ 时长落在各自契约上，帧数自然 = 时长 ÷ 刷新周期。
  //   ⚠ 保留 `Ease()` / `EaseWith()`：它们仍被断言与探针用于独立验证曲线本身
  //     （曲线是实现"缓入缓出"手感的一部分，与"是否锁帧"无关）。
  //   ⚠ 刻意**不留** `AdvanceFrame()` 空壳：留着等于给"重新引入锁帧"开口子，
  //     而锁帧与时长契约互斥这件事已经踩过一次（KI-152）。

  // ================= D41（2026-10-16 用户：「能不能完全复刻苹果那样的丝滑效果」）=================
  //
  // **第一步：单一进度源（时序一致性）** —— 这是"丝滑"的**必要条件**，且与"是不是弹簧"无关。
  //   问题（实测）：动画里曾有**多条互不相干的曲线**各自驱动不同属性 ——
  //     外框尺寸 ← progress；内容插值 ← pc（= 收起时 1-progress）；名称淡入 ← 再对 pc 做一次
  //     线性重映射 `(pc-0.40)/0.26`；块/面板交叉淡变 ← 又一套 0.15..0.30 的窗口。
  //     后果实测（收起逐帧）：名称消失的那一帧，窗口下留白从 **24 跳到 50（+26px）**
  //     —— 用户报的"收缩时下方间距大"就是这个错配，不是"文字有罪"。
  //   苹果的做法：**所有视觉属性都是同一个进度的函数**（"同一时间轴"）。
  //   ⇒ 本类现在只对外给一条 `progress()`，且它就是弹簧/缓动曲线的输出；
  //     渲染侧的一切映射（透明度、位置、尺寸、名称淡入）都必须写成 `f(progress)`，
  //     **不许再引入"另一条时间轴"**（例如按帧号/按墙钟另算一条）。
  //
  // **第二步：弹簧驱动（视觉风格）** —— 用物理弹簧替代"固定时长 + cubic-bezier"。
  //   参数与公式**照搬开源实现**，不自创：`wobble@1.5.1`（MIT，Facebook `rebound` 的 JS 移植，
  //   即 iOS/RN 弹簧那一脉）的欠阻尼解析解：
  //       ζ = c / (2·√(k·m))          —— 阻尼比
  //       ω₀ = √(k/m) / 1000          —— 无阻尼角频率（rad/ms）
  //       ω₁ = ω₀·√(1 − ζ²)           —— 阻尼振荡频率
  //       y(t) = 1 − e^(−ζω₀t)·[cos(ω₁t) + (ζω₀/ω₁)·sin(ω₁t)]
  //   三条同样照搬的工程细节：
  //     · **掐帧**：单帧时间步上限 `MAX_DELTA_TIME_MS = 1/60*1000*4`（宁可慢，不跳）
  //       —— 这与 D35 的"帧数锁定"是**同一个目的**的两种实现，二者取其一即可；
  //     · **静止判据用几何量**：`restVelocityThreshold` 与 `restDisplacementThreshold`（各 0.001）
  //       **都**满足才算停 —— 而不是"走满 N 帧就停"；
  //     · **末帧吸附**：停下时把值**精确置为终值**（消除亚像素漂移）。
  //
  //   ⚠ 风格取舍（必须让用户看到再定）：ζ < 1 是**欠阻尼 ⇒ 有可见过冲与回弹**
  //     （实测 ζ=0.78、500ms 时峰值 1.016，即"冲过头 1.6% 再稳住"）；
  //     ζ = 1 是**临界阻尼 ⇒ 无过冲**（更接近 macOS 部分动效）。
  //     过冲是**观感风格**，不是"流畅度"；两者都能"丝滑"。
  //     本实现把 ζ 作为可调参数并给出默认值，配套断言只钉"单调到 1 附近后稳定"，不钉过冲量。
  struct SpringConfig {
    // ---- D42（2026-10-16 用户：「先继续复刻苹果的效果」）：把 ζ 从"几乎临界"调到苹果区间 ----
    //   ζ = c / (2·√(k·m))。D41 的默认 (k=170,c=26,m=1) ⇒ ζ = **0.9971**
    //   ⇒ 临界阻尼 ⇒ **无过冲** ⇒ 观感仍是"平滑停止"，拿不到 iOS 那种"轻微冲过头再稳住"。
    //   苹果（UIKit / SwiftUI）常见区间 **ζ ≈ 0.7~0.9**（欠阻尼，1~2 次可见回弹）。
    //   ⇒ 取 **ζ = 0.80**（过冲 **+1.52%**，峰值出现在 ~394ms/500ms）：
    //     · 低到**肉眼可辨**的"稳稳落下"感（这是"苹果味"的主要来源）；
    //     · 又高到**不会显得弹**（+1.5% 在 275px 面板上 ≈ 4px，恰好是"呼吸"而非"弹跳"）。
    //   ⚠ 过冲是**观感风格**，不是"流畅度"；ζ=1.0 也完全"丝滑"（macOS 部分动效即如此）。
    //     故本值属**风格参数**，配套断言只钉"有可辨过冲且最终收敛"，**不钉**具体峰值
    //     （换 ζ 不应让门禁红）。对照件：docs/evidence/D42-spring-zeta-20261016.png
    //   ⚠ 峰值不能超过渲染侧的容忍：`AdvanceTo` 把 progress 夹在 [0,1.5]，
    //     而几何侧 `GrowRect(p)` 在 p>1 时会**超过终态尺寸**（正是过冲的表现），安全。
    double stiffness = 170.0;   // k
    double damping = 20.86;     // c ⇒ ζ = 20.86/(2·√170) = 0.800
    double mass = 1.0;          // m
  };
  // 弹簧曲线的当前取值（0..1，**可能略大于 1**=过冲）。未运行时返回 1。
  double springValue() const { return progress_; }
  void SetSpringForTest(const SpringConfig& c) { spring_ = c; }
  const SpringConfig& springForTest() const { return spring_; }
  // 静止判据（照搬 wobble 的**两个**阈值：位移与速度都满足才算停）。
  //   ⚠ 位移阈值取 1e-2（= 标定后 dur 处的残差），**不是** wobble 的 1e-3 ——
  //     理由见 .cpp 内的留痕：值域 0..1 + 时长标定下，1e-3 会让动画明显爬过头。
  static constexpr double kRestVelocityThreshold = 0.001;
  static constexpr double kRestDisplacementThreshold = 0.01;
  // 掐帧上限（wobble: 1/60*1000*4）
  static constexpr double kMaxDeltaTimeMs = 1000.0 / 60.0 * 4.0;
  // 弹簧解析解（静态、纯函数 —— 探针可直接逐点验；t 单位 = **毫秒**）
  static double SpringValueAt(double tMs, const SpringConfig& c);
  // 由 ζ 与 ω₀ 直接求值（ω₀ 单位 rad/ms）。产品路径用**时长标定**的 ω₀ 调它；
  //   探针可用任意 ζ/ω₀ 组合独立验曲线本身。**解析式只有这一处实现**（避免分叉）。
  static double SpringValueAtScaled(double tMs, double zeta, double omega0);
  // 由"整段时长"与"阻尼比"推算 ω₀，使弹簧在 `durMs` 处恰好安定（把弹簧与既有时长契约挂钩）。
  //   ⚠⚠ D45（2026-10-16）**签名增加了 ζ**，并且标定常数换成了 4.605170186 —— 理由如下，
  //     这是一处**真实存在过、且长期被帧数锁定掩盖**的缺陷（known-issues §39 KI-153）：
  //       · D41 的 6.6384 解的是**临界阻尼**下 `e^(−x)(1+x) = 0.01`，即"残差单调衰减到 1%"。
  //       · D42 把 ζ 从 0.997 调到 **0.80（欠阻尼）**后，弹簧会**穿过 1 来回振荡**：
  //           过零点处**瞬时残差 = 0**，极值点处**速度 = 0**，
  //         于是"残差 ≤ 1% 且 速度 ≤ 0.001"**在 ~68% 契约时长处就被满足** ⇒ 动画提前停。
  //       · 为什么一直没暴露：D35 把展开/收起**锁了 60 帧**，生长类动画**根本不走弹簧**；
  //         只有翻页(Page)走，而没人量过翻页时长。D45 取消锁帧后它立刻现形
  //         （实测展开 312ms / 收起 228ms，都只有契约的 ~62~68%）。
  //     **正解**：阻尼振荡"还剩多少没安定"要由**包络**度量，而不是瞬时值。
  //       包络 `env(t) = e^(−ζω₀t)`；令 `env(dur) = 位移阈值(0.01)`
  //         ⇒ `ζω₀·dur = −ln(0.01) = 4.605170186` ⇒ **`ω₀ = 4.605170186 / (ζ·dur)`**
  //       这样**任意 ζ** 下都在 `dur` 处恰好安定，标定与 ζ 解耦、也与振荡相位无关。
  //     实测（`tools/recheck/mock-d45-omega-calib.py`）：新口径下首停时刻 = 契约的 **1.00x**
  //       （展开 501ms / 收起 361ms），旧口径是 0.68x。
  static double Omega0ForDuration(int durMs, double zeta);
  // 标定常数 = **−ln(位移阈值)** = −ln(0.01) = 4.605170186（包络衰减到 1% 所需的指数）。
  //   ⚠ 不是 6.6384（那是临界阻尼下 `e^(−x)(1+x)=0.01` 的解，见上）。
  //   探针有一条断言把它与 `kRestDisplacementThreshold` 钉在一起，防两处各写一份而分叉。
  static constexpr double kOmega0Calibration = 4.605170185988091;
  // 启动时重置弹簧状态（Start 内调用）
  void ResetSpring();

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
  // D41：弹簧配置（产品默认；探针可用 SetSpringForTest 换 ζ 做对照）
  SpringConfig spring_{};
  // D41：弹簧的"起始值/速度"与累积时间（用于解析解与静止判据）
  double springTimeMs_ = 0.0;
  double springLastMs_ = 0.0;
  double springVelocity_ = 0.0;
  // 动画总开关：-1 = 未指定（跟系统）、0 = 强制关、1 = 强制开（探针用）
  int animEnabledOverride_ = -1;
};

}  // namespace mf
