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

bool Animator::AdvanceTo(double nowMs) {
  if (!running_) return false;   // 未运行 → 画面无变化（零重绘的判据）
  const int dur = durMs_;        // Start 时缓存（见 Start 注释：避免每帧一次系统调用）
  if (dur <= 0) {
    Finish();
    return true;   // 零时长动画也至少要出一帧（让调用方落定终态）
  }
  const double t = (nowMs - startMs_) / (double)dur;
  if (t >= 1.0) {
    Finish();
    return true;
  }
  const double p = Ease(t < 0 ? 0 : (t > 1 ? 1 : t));
  // 进度有实质变化才算"画面改变"（差 < 1/1000 视为无变化，避免浮点抖动导致的重绘）
  if (p - progress_ < 0.001 && p - progress_ > -0.001) return false;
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
