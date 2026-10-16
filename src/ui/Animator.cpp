// MacFolder · ui/Animator.cpp
#include "ui/Animator.h"

#include <cmath>

namespace mf {
namespace {

// QueryPerformanceCounter 频率一次性取（静态，避免每次调用的系统调用开销）
struct Qpc {
  double freqInv = 0.0;
  Qpc() {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    if (f.QuadPart > 0) freqInv = 1000.0 / (double)f.QuadPart;
  }
};
const Qpc& QpcOnce() {
  static const Qpc q;
  return q;
}

double QpcNowMs() {
  LARGE_INTEGER c{};
  QueryPerformanceCounter(&c);
  return (double)c.QuadPart * QpcOnce().freqInv;
}

// ---- 三次贝塞尔（单轴）----
// P0 = 0、P3 = 1，控制点 p1/p2；Horner 形式展开，避免 pow 的额外开销
inline double BezAxis(double p1, double p2, double t) {
  const double c = 3.0 * p1;
  const double b = 3.0 * (p2 - p1) - c;
  const double a = 1.0 - c - b;
  return ((a * t + b) * t + c) * t;
}
inline double BezAxisDeriv(double p1, double p2, double t) {
  const double c = 3.0 * p1;
  const double b = 3.0 * (p2 - p1) - c;
  const double a = 1.0 - c - b;
  return (3.0 * a * t + 2.0 * b) * t + c;
}

constexpr double kEps = 1e-9;
constexpr int kMaxNewton = 8;    // 牛顿步上限（标准实现用 4；这里留余量）
constexpr int kBisectIters = 64; // 二分兜底迭代（1/2^64 远超 double 精度）

}  // namespace

double Animator::Now() const { return clock_ ? clock_() : QpcNowMs(); }

bool Animator::SystemAnimationsEnabled() {
  // ⚠ 2026-10-15：本函数**只作诊断用途**（探针打印本机设置值），
  //   **不再**参与"要不要播动画"的决策 —— 见 animationsEnabled() 的说明。
  BOOL enabled = TRUE;
  if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) return true;
  return enabled != FALSE;
}

bool Animator::animationsEnabled() const {
  // ---- 2026-10-15 口径变更（用户明确要求）：「不能自己做动画效果吗，为什么非要依赖 Windows」----
  // 结论：**默认就是开**，与 Windows 的「动画效果」总开关**解耦**。
  //
  // 为什么这是对的（此前是错的）：
  //   · 本挂件的展开动画**完全由我们自己实现** —— 自研的 `cubic-bezier` 反解（见下方 EaseWith）、
  //     `QueryPerformanceCounter` 时基、`SetTimer` 驱动、自绘帧、`UpdateLayeredWindow` 合成。
  //     **没有一处用到系统的动画设施**，因此"系统关了动画效果"在技术上并不妨碍我们播放。
  //   · `SPI_GETCLIENTAREAANIMATION` 是**无障碍偏好**（用户嫌动画晃眼），它约束的是
  //     **系统/标准控件**的动画。我们把它当成"我们也不能动"的硬闸门，属于**过度耦合**：
  //     本机该开关为关 ⇒ 挂件**永远不播动画**，等于这个特性没做（用户原话"没有落地"）。
  //   · 正确做法：**默认自己播**；想关的人用**显式**开关关（`--no-anim`）——
  //     这也把"关掉"从"隐式跟随系统"变成"用户明确表达"。
  //
  // 保留显式覆盖（探针与 `--no-anim` 都用它）：0 = 强制关、1 = 强制开、其它 = 默认开。
  if (animEnabledOverride_ >= 0) return animEnabledOverride_ != 0;
  return true;
}

void Animator::SetAnimationsEnabledForTest(bool on) { animEnabledOverride_ = on ? 1 : 0; }

int Animator::durationMs() const {
  // 降级（UI-v4 §7）：系统「显示动画」关闭 ⇒ 所有时长归零、直接切换状态。
  //   放在 durationMs() 里而不是散在各调用点：这样"归零"只有一处实现，
  //   AdvanceTo 的 `dur <= 0` 分支天然把它变成"一帧落终态"。
  if (!animationsEnabled()) return 0;
  switch (kind_) {
    // ---- 2026-10-15 用户诉求「做一个缓慢缩放的过渡效果」⇒ 契约变更（D30；UI-v6 §7）----
    // 为什么必须**同时**改时长与曲线（实测证据，tools/recheck/mock-transition-timing.py）：
    //   旧值 300ms + `cubic-bezier(.16,1,.3,1)` 在 **t=100ms 就走完 90%**、t=200ms 99%
    //   ⇒ 观感不是"缓慢"，而是"前 100ms 一下弹开、后面 200ms 爬最后 10%"（前段极快是那条
    //     曲线的性质：初速 dy/dx=6.25）。**只拉长时长不改曲线，仍然是"弹开"**（候选 B 实测：
    //     450ms 时 t=100ms 仍走 79%）⇒ 故改为 500ms + `cubic-bezier(.4,0,.2,1)`：
    //     t=100ms 13%、200ms 61%、300ms 88%、500ms 100%（真正的缓入-缓出，全程都在动）。
    case AnimKind::Expand: return 500;
    // 收起按 0.72 比例同步拉长（旧 220/300=0.73）：收得比展略快，但不再"啪一下收回"。
    case AnimKind::Collapse: return 360;
    case AnimKind::Page: return 220;   // 翻页不属于本次诉求，保持原值
    default: return 0;
  }
}

void Animator::Start(AnimKind kind) {
  if (kind == AnimKind::None) {
    Stop();
    return;
  }
  // 同型动画进行中 → 只改方向（kind 已是目标），不重置时钟：避免"来回点"时动画永远重来
  if (running_ && kind_ == kind) return;
  kind_ = kind;
  // 降级（UI-v4 §7）：系统「显示动画」关闭 ⇒ 时长 0 ⇒ **不进入动画态**，直接落终态。
  //   之所以在这里就 Finish（而不是等第一次 AdvanceTo）：否则 Start 之后那一帧
  //   `progress_ = 0` 会被调用方渲染成"空面板"，用户看到一次闪白/闪空 —— 那不是"直接切换状态"。
  if (durationMs() <= 0) {
    Finish();
    return;
  }
  running_ = true;
  progress_ = 0.0;
  frameIndex_ = 0;      // D35：帧数锁定从第 0 帧起
  startMs_ = Now();
  ResetSpring();        // D41：弹簧状态归零（springLastMs_ 用 Now() 起算）
  springLastMs_ = startMs_;
  // 本段动画的**有效时长**在 Start 时定一次：
  //   ⚠ `durationMs()` 内含 `SystemParametersInfo(SPI_GETCLIENTAREAANIMATION)` 查询，
  //   而 `AdvanceTo()` 每帧都要用时长 ⇒ 若在帧里调，等于**每帧一次系统调用**。
  //   动画期间该设置不会变，故在 Start 缓存（自检仍可直接断言 `durationMs()`）。
  durMs_ = durationMs();
}

void Animator::Stop() {
  running_ = false;
  kind_ = AnimKind::None;
  progress_ = 1.0;
  frameIndex_ = kFrameLockCount;
}

void Animator::Finish() {
  running_ = false;
  progress_ = 1.0;
  frameIndex_ = kFrameLockCount;
  // kind_ 保留（调用方要据此做收尾，例如把最终态落定），由下一次 Start 覆盖
}

bool Animator::Advance() { return AdvanceTo(Now()); }

// ---- D35：帧数锁定推进（用户「把缩小和放大的动画都锁定 60 帧」）----
//   每调用一次 = 画一帧，进度 = Ease(frameIndex / 60)。与墙钟无关 ⇒ 帧序列完全可复现。
//   `Advance()`（时间驱动）仍保留：探针的虚拟时钟用例与翻页动画走它。
bool Animator::AdvanceFrame() {
  if (!running_) return false;         // 未运行 → 不该重绘
  if (kFrameLockCount <= 0) { Finish(); return true; }
  if (frameIndex_ >= kFrameLockCount) { Finish(); return true; }
  ++frameIndex_;
  const double x = frameIndex_ / (double)kFrameLockCount;
  if (frameIndex_ >= kFrameLockCount) {
    // 末帧：落终态（progress = 1）。先算再 Finish，保证"最后一帧 == 终态"。
    progress_ = 1.0;
    Finish();
    progress_ = 1.0;
    return true;
  }
  progress_ = Ease(x);
  return true;
}

// ---- D41：弹簧解析解（照搬 wobble@1.5.1 / rebound 的欠阻尼分支）----
//   y(t) = 1 − e^(−ζω₀t)·[cos(ω₁t) + (ζω₀/ω₁)·sin(ω₁t)]
//   ⚠ 单位：`t` 是**毫秒**（wobble 的 ω₀ 定义为 √(k/m)/1000，即 rad/ms）。
//     第一版画图脚本把它当"归一化 0..1"喂进去，得到"全程恒等于 1"的荒谬曲线；
//     已修正并在此写明单位，避免再犯。
//   ⚠ 起点：动画从 0 走到 1，故取 x₀ = toValue − fromValue = 1、初速 v₀ = 0。
double Animator::SpringValueAt(double tMs, const SpringConfig& c) {
  double zeta = c.damping / (2.0 * std::sqrt(c.stiffness * c.mass));
  if (zeta > 1.0) zeta = 1.0;
  const double omega0 = std::sqrt(c.stiffness / c.mass) / 1000.0;   // rad/ms
  return SpringValueAtScaled(tMs, zeta, omega0);
}

// 给定 ζ 与 ω₀ 的解析解。
//   为什么要把"标定得到的 ω₀"与"由 k/m 得到的 ω₀"统一到一个函数：
//     产品路径用**时长标定**的 ω₀（保时长契约），而探针要能独立验"某个 ζ/ω₀ 组合的曲线本身"。
//     两处各写一份解析式必然分叉（KI-102 同族），故只有这一个实现。
double Animator::SpringValueAtScaled(double tMs, double zeta, double omega0) {
  if (tMs <= 0.0) return 0.0;
  const double x0 = 1.0;   // 位移：0 → 1
  const double v0 = 0.0;   // 初速
  if (zeta < 1.0) {
    const double omega1 = omega0 * std::sqrt(1.0 - zeta * zeta);
    const double env = std::exp(-zeta * omega0 * tMs);
    return 1.0 - env * ((v0 + zeta * omega0 * x0) / omega1 * std::sin(omega1 * tMs) +
                        x0 * std::cos(omega1 * tMs));
  }
  const double env = std::exp(-omega0 * tMs);
  return 1.0 - env * (x0 + (v0 + omega0 * x0) * tMs);
}

// 由"期望总时长"反推 ω₀：让弹簧在 `durMs` 处**恰好到位 99%**（残差 1%）。
//   为什么需要它：弹簧本身**没有时长概念**，会一直衰减下去；
//   而产品的动画有"展开 500ms / 收起 360ms"的既有契约（D30）。
//   ⇒ 用时长标定 ω₀，既保留弹簧的**形状**（过冲/回弹），又让"多久到位"落在既有契约上。
//
//   ⚠⚠ 标定常数是 **6.6384**，不是 4.6 —— 这里我第一版算错过，如实留痕：
//     我最初按"包络 e^(−ζω₀·dur) 衰减到 1%"取 4.6（因为 e^−4.6≈0.01）。
//     但**包络 ≠ 残差**：临界阻尼下 `1 − y(t) = e^(−ω₀t)·(1 + ω₀t)`，多乘了一个 `(1+ω₀t)` 因子。
//     实测后果（探针当场报红）：500ms 时只到 **0.9453**（残差 5.5%）⇒ 静止判据（1e-3）
//     **永远不满足** ⇒ 动画卡在中途不动（实测停在 progress=0.1295 那一帧）。
//     正解：解 `e^(−x)·(1+x) = 0.01` ⇒ **x = 6.6384**。
//     修正后实测：500ms 处到达 0.990（残差 1%），25%/50%/75% 分别为 0.494/0.844/0.959。
double Animator::Omega0ForDuration(int durMs) {
  if (durMs <= 0) return 0.030;
  return kOmega0Calibration / (double)durMs;   // kOmega0Calibration = 6.6384（见头文件）
}

// D41：动画启动时重置弹簧状态
void Animator::ResetSpring() {
  springTimeMs_ = 0.0;
  springLastMs_ = 0.0;
  springVelocity_ = 0.0;
}

bool Animator::AdvanceTo(double nowMs) {
  if (!running_) return false;   // 未运行 → 画面无变化（零重绘的判据）
  const int dur = durMs_;        // Start 时缓存（见 Start 注释：避免每帧一次系统调用）
  if (dur <= 0) {
    Finish();
    return true;   // 零时长动画也至少要出一帧（让调用方落定终态）
  }
  // ---- D41：弹簧驱动（含**掐帧**：单帧时间步有上限，宁可慢也不跳）----
  //   ⚠ 这一段替代了原来的 `t = (now - start)/dur` 线性时间轴。
  //     保留 `durMs_` 的作用：只用于**标定 ω₀**（见 Omega0ForDuration），
  //     不再当作"到点即停"的硬阈值 —— 停止改由**几何静止判据**决定（照搬 wobble）。
  double dt = nowMs - springLastMs_;
  if (dt < 0.0) dt = 0.0;
  // ---- 掐帧（照搬 wobble 的 MAX_DELTA_TIME_MS）----
  //   ⚠⚠ 一处**必要的偏离**，如实登记：wobble 的掐帧语义是"**丢弃**超出的时间"
  //     （`deltaTime = MAX`，剩下的不要了）—— 它的场景是 rAF 连续驱动，丢一点无所谓。
  //     但本项目的**探针用虚拟时钟**，会**一次跳很久**（`fakeNow = x*dur`）来验某个进度点；
  //     若照搬"丢弃"，那一次跳转只能前进 MAX_DELTA_TIME_MS（66.7ms），
  //     剩余时间**凭空消失** ⇒ 动画永远到不了目标进度（实测：卡在 0.222）。
  //   ⇒ 这里改成"**按上限切分成多个子步，逐个子步推进时间轴**"：
  //     既保住"单子步不超过 MAX_DELTA_TIME_MS"（数值稳定 / 不跳变），
  //     又**不丢失**真实流逝的时间（总量守恒）。这与 wobble 的差别只在"丢不丢时间"，
  //     在正常的逐帧驱动下两者**行为一致**（每帧 dt 本来就在上限内）。
  while (dt > 0.0) {
    const double step = (dt > kMaxDeltaTimeMs) ? kMaxDeltaTimeMs : dt;
    springTimeMs_ += step;
    dt -= step;
  }
  springLastMs_ = nowMs;

  // ω₀ 由**时长契约**标定（而不是直接照搬 wobble 的 k/m ⇒ 那会让"多久稳定"失去约束）
  const double durMs = (double)dur;
  const SpringConfig sc = spring_;
  double zeta = sc.damping / (2.0 * std::sqrt(sc.stiffness * sc.mass));
  if (zeta > 1.0) zeta = 1.0;
  const double omega0 = Omega0ForDuration(dur);
  const double v = SpringValueAtScaled(springTimeMs_, zeta, omega0);
  // 数值微分求速度（用于静止判据）：用 1ms 步长，避免 ζ→1 处解析速度式的除零风险
  const double vNext = SpringValueAtScaled(springTimeMs_ + 1.0, zeta, omega0);
  const double vel = (vNext - v);   // Δ值/1ms
  springVelocity_ = vel;

  // ---- 静止判据（照搬 wobble：位移与速度**都**低于阈值才算停）----
  //   ⚠ 与 wobble 的一处**必要差异**（如实登记）：wobble 的阈值是给"任意量纲的弹簧"用的
  //     （它的 fromValue/toValue 可以是像素、可以是 0..1）。我们这里值域恒为 0..1，
  //     而标定只保证 `dur` 处残差 1%（1e-2），**远大于** wobble 的 1e-3 阈值
  //     ⇒ 若直接照搬 1e-3，动画会越过 dur 继续"爬"很久（实测：600ms 仍有 2.5% 残差）。
  //   故把**位移阈值**按"标定后 dur 处的残差"取（1e-2），速度阈值沿用 wobble 的相对口径。
  //     这样"多久到位"与时长契约一致，而"是否已停"仍由**几何量**判（不是"走满 N 帧"）。
  const bool atRest = (std::fabs(1.0 - v) <= kRestDisplacementThreshold) &&
                      (std::fabs(vel) <= kRestVelocityThreshold);
  if (atRest) {
    Finish();      // 末帧**吸附**：Finish 会把 progress_ 精确置 1（见其实现）
    return true;
  }
  const double p = (v < 0.0) ? 0.0 : ((v > 1.5) ? 1.5 : v);   // 允许过冲到 1.5，超出即夹（防御）
  // 进度有实质变化才算"画面改变"（差 < 1/1000 视为无变化，避免浮点抖动导致的重绘）
  if (p - progress_ < 0.0005 && p - progress_ > -0.0005) return false;
  progress_ = p;
  return true;
}

// CSS `cubic-bezier(x1,y1,x2,y2)` 的**正确语义**：给时间进度 x，求曲线上横坐标为 x 的那点的 y。
//   ⚠ 不能直接用 y(t)：那是参数式；对 y1=y2=1 它恰好等于 1-(1-t)^3，与"x 处的 y"**不是同一个函数**
//   （实测最大差 0.2658 进度 ≈ 80ms/300ms）。必须对 x 反解参数 t 再取 y。
double Animator::EaseWith(double x, double x1, double y1, double x2, double y2) {
  if (x <= 0.0) return 0.0;
  if (x >= 1.0) return 1.0;
  // 横坐标控制点必须落在 [0,1] 内，否则 x(t) 不单调、反解无意义（CSS 规范同样限制 x）。
  //   越界时退回线性：宁可"没有缓动"，也绝不能返回 NaN 把整帧画面毁掉。
  if (!(x1 >= 0.0 && x1 <= 1.0) || !(x2 >= 0.0 && x2 <= 1.0)) return x;

  // ① 牛顿迭代（初值取 t = x；对本组曲线足够快）
  double t = x;
  bool converged = false;
  for (int i = 0; i < kMaxNewton; ++i) {
    const double fx = BezAxis(x1, x2, t) - x;
    if (std::fabs(fx) < kEps) {
      converged = true;
      break;
    }
    const double d = BezAxisDeriv(x1, x2, t);
    if (std::fabs(d) < 1e-12) break;   // 导数为 0（曲线端点附近）→ 交给二分
    const double nt = t - fx / d;
    if (!(nt >= 0.0 && nt <= 1.0)) break;   // 跳出区间 → 交给二分，不要硬走
    t = nt;
  }

  // ② 二分兜底：牛顿不收敛时保证仍有确定解（无 SABOTAGE 空间：两条路都收敛到同一根）
  if (!converged) {
    double lo = 0.0, hi = 1.0;
    t = 0.5;
    for (int i = 0; i < kBisectIters; ++i) {
      const double cur = BezAxis(x1, x2, t);
      if (std::fabs(cur - x) < kEps) break;
      if (cur < x) lo = t;
      else hi = t;
      t = 0.5 * (lo + hi);
    }
  }
  return BezAxis(y1, y2, t);
}

// 按动画类型取曲线（UI-v4 §7 动效规格表；三条都是 CSS 标准曲线）
double Animator::Ease(double t) const {
  if (t <= 0.0) return 0.0;
  if (t >= 1.0) return 1.0;
  switch (kind_) {
    // 展开 500ms：cubic-bezier(.4,0,.2,1)（Material "standard" easing；先缓后匀、全程都在动）。
    //   2026-10-15 契约变更（D30 / UI-v6 §7）：旧值 300ms + (.16,1,.3,1) 前段极快
    //   （t=100ms 已 90%）—— 用户要的"缓慢缩放"必须换曲线，理由与实测见 durationMs() 处注释。
    case AnimKind::Expand: return EaseWith(t, 0.4, 0.0, 0.2, 1.0);
    // 收起 360ms：cubic-bezier(.4,0,.6,1)（标准 ease-in-out；曲线不变，只同步拉长时长）
    case AnimKind::Collapse: return EaseWith(t, 0.4, 0.0, 0.6, 1.0);
    // 翻页 220ms：ease-out = cubic-bezier(0,0,.58,1)（CSS 关键字 ease-out 的定义值）
    case AnimKind::Page: return EaseWith(t, 0.0, 0.0, 0.58, 1.0);
    default: return t;
  }
}

}  // namespace mf
