// MacFolder · ui/Animator.cpp
#include "ui/Animator.h"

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

}  // namespace

double Animator::Now() const { return clock_ ? clock_() : QpcNowMs(); }

int Animator::durationMs() const {
  switch (kind_) {
    case AnimKind::Expand: return 300;
    case AnimKind::Collapse: return 220;
    case AnimKind::Page: return 220;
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
  running_ = true;
  progress_ = 0.0;
  startMs_ = Now();
}

void Animator::Stop() {
  running_ = false;
  kind_ = AnimKind::None;
  progress_ = 1.0;
}

void Animator::Finish() {
  running_ = false;
  progress_ = 1.0;
  // kind_ 保留（调用方要据此做收尾，例如把最终态落定），由下一次 Start 覆盖
}

bool Animator::Advance() { return AdvanceTo(Now()); }

bool Animator::AdvanceTo(double nowMs) {
  if (!running_) return false;   // 未运行 → 画面无变化（零重绘的判据）
  const int dur = durationMs();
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

double Animator::Ease(double t) {
  if (t <= 0) return 0;
  if (t >= 1) return 1;
  const double u = 1.0 - t;
  return 1.0 - u * u * u;   // easeOutCubic
}

}  // namespace mf
