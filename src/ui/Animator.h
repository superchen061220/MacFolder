#pragma once
// MacFolder · ui/Animator.h
// B4 切片 4：展开/收起/翻页的时间驱动动画。
//
// 规格（设计-v4 §4 与 UI-v3 §5/§6）：
//   · 展开 300ms、收起 220ms、翻页 220ms；
//   · 缓动用 `1 - (1-t)^3`（easeOutCubic，近似 UI 的 cubic-bezier(0.16,1,0.3,1)）；
//   · 展开动画属性：透明度 0→1、缩放 0.92→1；
//   · 帧对齐 `DwmFlush()`（本类不调，由调用方在取帧后调）；
//   · **动画结束后停止计时器**（设计 §7.8：SetTimer 只在动画期间存在）。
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

  // 缓动：easeOutCubic = 1-(1-t)^3（UI 的 cubic-bezier(0.16,1,0.3,1) 近似）
  static double Ease(double t);

 private:
  void Finish();

  Clock clock_;
  AnimKind kind_ = AnimKind::None;
  bool running_ = false;
  double startMs_ = 0.0;
  double progress_ = 1.0;
};

}  // namespace mf
