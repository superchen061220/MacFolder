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
    // ---- 2026-10-21 口径对齐：这三个数是**弹簧标定的时长基准**，不是 bezier 播放时长 ----
    //   上屏曲线由 `AdvanceTo` 的临界阻尼弹簧给出（ζ≈1，ω₀ = 8.7829/dur）。
    //   按 dur=500 复算的进度：100ms 52.4% / 200ms 86.6% / 300ms 96.8% / 500ms 99.85%（末帧吸附）。
    //   ⚠ 下面这段 D30 的 bezier 记录**保留为历史依据**（为什么时长从 300 改 500），
    //     但它描述的不是现行上屏曲线；`Ease()` 只服务探针/对照，产品不再调用。
    //   历史（D30，2026-10-15）：旧值 300ms + `(.16,1,.3,1)` 在 t=100ms 走完 90%、
    //     t=200ms 99% ⇒ "前 100ms 一下弹开、后面 200ms 爬最后 10%"；只拉长时长无效
    //     （450ms 时 t=100ms 仍走 79%）⇒ 改 500ms + `(.4,0,.2,1)`（当时实测 13/61/88%）。
    case AnimKind::Expand: return 500;
    // 收起按 0.72 比例同步拉长（旧 220/300=0.73）：收得比展略快，但不再"啪一下收回"。
    case AnimKind::Collapse: return 360;
    case AnimKind::Page: return 220;   // 翻页不属于本次诉求，保持原值
    case AnimKind::Resize: return 300; // 网格容量切换平滑弹簧过渡
    default: return 0;
  }
}

void Animator::Start(AnimKind kind) { Start(kind, 0.0); }

void Animator::Start(AnimKind kind, double visualRangePx) {
  if (kind == AnimKind::None) {
    Stop();
    return;
  }
  // 同型动画进行中 → 无动作（进度继续；重复调用不该让动画重来）；
  // Resize 支持连点切换时从当前帧平滑重起新终点。
  if (running_ && kind_ == kind && kind != AnimKind::Resize) return;

  // ---- 2026-10-21：生长类动画**反向接续几何** ----
  //   只有 Expand↔Collapse 之间才谈得上"接续"：翻页不动窗口，几何口径也不同。
  const bool wasGrowth = (kind_ == AnimKind::Expand || kind_ == AnimKind::Collapse);
  const bool isGrowth = (kind == AnimKind::Expand || kind == AnimKind::Collapse);
  const bool reverse = running_ && wasGrowth && isGrowth;
  // 几何 t 的连续性 ⇒ 新进度 = 1 − 旧进度（推导见头文件 Start 注释）
  double p0 = reverse ? (1.0 - progress_) : 0.0;
  if (p0 < 0.0) p0 = 0.0;
  if (p0 > 1.0) p0 = 1.0;

  kind_ = kind;
  // 降级（UI-v4 §7）：系统「显示动画」关闭 ⇒ 时长 0 ⇒ **不进入动画态**，直接落终态。
  //   之所以在这里就 Finish（而不是等第一次 AdvanceTo）：否则 Start 之后那一帧
  //   `progress_ = 0` 会被调用方渲染成"空面板"，用户看到一次闪白/闪空 —— 那不是"直接切换状态"。
  const int fullMs = durationMs();
  if (fullMs <= 0) {
    Finish();
    return;
  }
  // 已经到端点（反向发生在末帧附近）：没有可播的距离，直接落终态
  if (p0 >= 0.999) {
    Finish();
    return;
  }
  running_ = true;
  progress_ = p0;
  // D58：本段的视觉行程（px）。0 = 调用方没提供（探针/独立曲线自测）⇒ 判停退回旧口径。
  visualRangePx_ = (visualRangePx > 0.0) ? visualRangePx : 0.0;
  startMs_ = Now();
  ResetSpring();        // D41：弹簧状态归零（springLastMs_ 用 Now() 起算）
  springLastMs_ = startMs_;
  // 本段从"剩余距离"起弹：x0 = 1 − p0（正常段 = 1）
  springX0_ = 1.0 - p0;
  // 本段时长按剩余距离缩放：反向只走剩下那一截，不该按整段时长慢慢爬
  //   （例：展开到 52% 时收起 ⇒ 360×0.476 ≈ 171ms，而不是 360ms 里爬 48%）
  durMs_ = (p0 > 0.0) ? (int)std::lround((double)fullMs * springX0_) : fullMs;
  if (durMs_ < 1) durMs_ = 1;
  // 本段的有效时长口径见 effectiveDurationMs()（日志/达成率必须用它）
}

void Animator::Stop() {
  running_ = false;
  kind_ = AnimKind::None;
  progress_ = 1.0;
  springX0_ = 1.0;
  springV0_ = 0.0;
  springTimeMs_ = 0.0;
  springVelocity_ = 0.0;
}

void Animator::Finish() {
  running_ = false;
  progress_ = 1.0;
  // kind_ 保留（调用方要据此做收尾，例如把最终态落定），由下一次 Start 覆盖
  // 本段残差归零：下一次正常 Start 会重新置 1（反向接续段由 Start 置为剩余距离）
  springX0_ = 1.0;
  springV0_ = 0.0;
}

bool Animator::Advance() { return AdvanceTo(Now()); }

// ---- D57：时钟锚定（见头文件说明）----
//   只动 `springLastMs_`，**不动** `startMs_/progress_/durMs_`：
//   于是"起点姿态"（已在 Start 之后由调用方画过的那一帧）继续有效，只是弹簧从此刻才开始计时。
void Animator::AnchorClockToNow() {
  if (running_ && springTimeMs_ <= 0.0) springLastMs_ = Now();
}

// ---- D45（2026-10-16 用户：「不锁帧率了」）：`AdvanceFrame()` 已整体删除 ----
//   原实现（D35）：每调用一次 = 画一帧，进度 = `Ease(frameIndex / 60)`，与墙钟无关。
//   删除原因见 Animator.h 的 D45 段与 known-issues §39 KI-149/KI-152 ——
//   核心是"锁 60 帧"与"收起 360ms 契约"在 120Hz 上物理互斥，且它挡住了 D41/D42 的弹簧。
//   现在展开/收起/翻页**共用** `Advance()` 这一条时间/弹簧路径。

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
//   x0 / v0：该段的**残差**起点与残差初速（x = 1 − 值，故 t=0 时值 = 1 − x0）。
//     默认 (1, 0) 与旧实现逐值一致；反向接续段由 Animator::Start 传 x0 = 剩余距离、v0 = 0。
double Animator::SpringValueAtScaled(double tMs, double zeta, double omega0, double x0, double v0) {
  if (tMs <= 0.0) return 1.0 - x0;
  if (zeta < 1.0) {
    const double omega1 = omega0 * std::sqrt(1.0 - zeta * zeta);
    const double env = std::exp(-zeta * omega0 * tMs);
    return 1.0 - env * ((v0 + zeta * omega0 * x0) / omega1 * std::sin(omega1 * tMs) +
                        x0 * std::cos(omega1 * tMs));
  }
  const double env = std::exp(-omega0 * tMs);
  return 1.0 - env * (x0 + (v0 + omega0 * x0) * tMs);
}

// 由"期望总时长"与"阻尼比"反推 ω₀ —— 让弹簧在 `durMs` 处**恰好回到目标值 1**（D53 口径）。
//   ζ < 1（欠阻尼，产品默认 0.7999）：值会穿过 1、冲过头、再回落。穿越点由方程
//       `cos(ω₁t) + (ζω₀/ω₁)·sin(ω₁t) = 0` 给出 ⇒ `tan(ω₁t) = −√(1−ζ²)/ζ`，令 φ = atan(√(1−ζ²)/ζ)：
//         · 首次穿越（值从下往上穿过 1）：`ω₁·dur = π − φ`
//         · 回落穿越（冲过头后落回 1）：  `ω₁·dur = 2π − φ`   ← kShapeReturnAtDur 默认取这条
//       两种取法都让 `y(dur)` **精确等于 1**（末帧吸附不再产生跳变），差别只在**形状**：
//         · 回落穿越：动画期内**有过冲**（峰值 1 + e^(−ζπ/√(1−ζ²))，ζ=0.8 ⇒ +1.52%），
//           但中段更快（y(0.4) = 0.98），且 55% 之后的回落在 0.1px/帧 量级；
//         · 首次穿越：动画期内**无过冲**（峰值落在 1.26·dur），全程最慢（y(0.4) = 0.56），
//           每帧位移 ≥0.1px 一直持续到 100%。
//   ζ ≥ 1：值单调逼近 1、永不穿越 ⇒ 用**值残差**标定（解 `e^(−x)(1+x) = kRestValueTol`）。
//
//   ⚠⚠ 为什么**必须**改成"值口径"（这是一处真实缺陷，known-issues D53 / KI-168）：
//     旧口径 `ω₀ = −ln(0.01)/(ζ·dur)` 只把**包络**压到 1%，值在 dur 处仍差 **1.36%**
//     （实测 ζ=0.8：`y(500) = 1.0136` ⇒ **2.45px** @275px 面板）。而 ζ<1 的弹簧在
//     **72.3%** 契约时长处就先穿过 1 ⇒ 渲染侧 `p ≥ 1 → 终态` 的夹取把过冲与这点残差
//     一起吃掉 ⇒ **运动在 72% 处硬停**。逐帧图 sha256 实测（探针落盘）：
//       展开 p=1.000/1.003/1.007/1.011/1.013/1.014/1.015 共 **7 帧**、
//       收起最后 **6/22 帧**，与静止终态**逐字节相同**。
//   ⚠ 也**不要**试图只放开夹取而不改标定：那样 `y(dur)` 的 1.36% 残差会变成
//     Finish 处的 **2.45px 跳变**（这一条是本轮先算出来、才决定改标定的）。
double Animator::Omega0ForDuration(int durMs, double zeta) {
  if (durMs <= 0) return 0.030;
  // ζ 为 0 会让公式除零；夹一个很小的正数（纯无阻尼本就没有"安定"的概念，属非法输入）
  const double z = (zeta > 1e-6) ? zeta : 1e-6;
  if (z >= 1.0) return kCritSettleExponent / (double)durMs;
  const double s = std::sqrt(1.0 - z * z);   // = sin φ
  const double phi = std::atan(s / z);       // φ ∈ (0, π/2)
  const double kPi = 3.14159265358979323846;
  const double ang = kShapeReturnAtDur ? (2.0 * kPi - phi) : (kPi - phi);
  return (ang / (double)durMs) / s;          // ω₀ = ω₁/√(1−ζ²)
}

// D41：动画启动时重置弹簧状态
void Animator::ResetSpring() {
  springTimeMs_ = 0.0;
  springLastMs_ = 0.0;
  springVelocity_ = 0.0;
  springX0_ = 1.0;   // 正常段 = 从 0 走到 1；反向接续段由 Start 覆写
  springV0_ = 0.0;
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
  //     `durMs_` 有两个作用（D53 起）：① 标定 ω₀（见 Omega0ForDuration）；
  //     ② 作为静止判据的**下界**（"时间没到不许停"，见下方 atRest）——
  //       但**不是**"到点就无条件停"：还要看值残差与速度两个守卫（守卫不满足时 1.1·dur 强制停）。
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
  // 2026-11-01 修复：休眠/断点恢复后 dt 可能是几小时。下面的子步循环会按 66.7ms 切分，
  //   8 小时 ≈ 43 万次迭代，全部在 UI 线程同步跑完（表现为"唤醒后卡一下"）。
  //   超过 10s 视为**一次性大跳**：直接把时间轴推到 now，不再逐子步追赶。
  //   ⚠ 不丢时间（springTimeMs_ 加上整段 dt）⇒ 后续 atRest 判据自然成立；
  //     探针的虚拟时钟跳转是 `x*dur`（<10s），行为逐值不变。
  constexpr double kMaxCatchUpTotalMs = 10000.0;
  if (dt > kMaxCatchUpTotalMs) {
    springTimeMs_ += dt;
    dt = 0.0;
  }
  while (dt > 0.0) {
    const double step = (dt > kMaxDeltaTimeMs) ? kMaxDeltaTimeMs : dt;
    springTimeMs_ += step;
    dt -= step;
  }
  springLastMs_ = nowMs;

  // ω₀ 由**时长契约 + 阻尼比**标定（而不是直接照搬 wobble 的 k/m ⇒ 那会让"多久安定"失去约束）
  const SpringConfig sc = spring_;
  double zeta = sc.damping / (2.0 * std::sqrt(sc.stiffness * sc.mass));
  if (zeta > 1.0) zeta = 1.0;
  const double omega0 = Omega0ForDuration(dur, zeta);
  // 本段从残差 springX0_ 起弹（正常段 = 1；反向接续段 = 剩余距离），v0 恒为 0（见 Start 注释）
  const double v = SpringValueAtScaled(springTimeMs_, zeta, omega0, springX0_, springV0_);
  // 数值微分求速度（用于静止判据）：用 1ms 步长，避免 ζ→1 处解析速度式的除零风险
  const double vNext =
      SpringValueAtScaled(springTimeMs_ + 1.0, zeta, omega0, springX0_, springV0_);
  const double vel = (vNext - v);   // Δ值/1ms
  springVelocity_ = vel;

  // ---- 静止判据（D53 口径：**时间到 + 值残差 + 速度**，三者都要满足）----
  //   ⚠⚠ 为什么必须有"时间到 `dur`"这一条（D53，逐帧实测）：
  //     旧口径下两个守卫在 **61~68%** 契约时长处就已满足（欠阻尼振荡的过零点/极值点；
  //     KI-153 用"包络"修过一次，但那只压住了"提前停"的一半）。本轮新标定让 dur 处
  //     env = 5.4e-4、|y′| = 1.0e-5 ⇒ 守卫在 dur **之前**早就满足了 ⇒ 若只认守卫，
  //     动画会在 61% 处截断，并把此刻 1.36% 的残差**跳**掉。
  //   ⚠ 位移项由"包络"换成**值残差**：包络只说明振幅还剩多少，**值**才是用户看得见的量
  //     （旧口径 dur 处包络已达 1%，值却还差 1.36% = 2.45px，见 Omega0ForDuration 的 D53 段）。
  //   ⚠ 守卫不满足时**仍在 1.1·dur 处强制停**：否则标定一旦被改坏（dur 处残差偏大），
  //     动画会一路跑到"回落穿越点"（对别的形状口径可到 ~1.6·dur）⇒ 时长契约变成看运气。
  //     1.1 的余量足够吸收一个迟到的帧（最坏 66.7ms 掐帧步）。
  const double valueResidual = std::fabs(v - 1.0);
  // ---- D58：判停（两条口径，见 Animator.h 的 Start 第二段注释）----
  //  · 产品路径（visualRangePx_ > 0）：由**视觉位移**决定，`dur` 只是上限；
  //  · 探针/独立曲线自测（= 0）：保持 D53 的旧口径（时间到 + 值残差 + 速度），曲线断言不受影响。
  bool atRest = false;
  if (visualRangePx_ > 0.0) {
    const double vPxPerMs = std::fabs(vel) * visualRangePx_;        // 每毫秒的视觉位移（px）
    const double residualPx = valueResidual * visualRangePx_;       // 剩余视觉距离（px）
    atRest = ((vPxPerMs <= kRestVisualPxPerMs) && (residualPx <= kRestResidualPx)) ||
             (springTimeMs_ >= (double)dur);   // 上限：到 dur 无条件停（时长契约不失控）
  } else {
    atRest = (springTimeMs_ >= (double)dur) &&
             ((valueResidual <= kRestValueTol) || (springTimeMs_ >= (double)dur * 1.1)) &&
             (std::fabs(vel) <= kRestVelocityThreshold);
  }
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
