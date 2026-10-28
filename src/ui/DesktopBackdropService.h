#pragma once
// MacFolder · ui/DesktopBackdropService.h
// D77b（2026-10-25）：桌面宿主快照的**异步执行器**。
//
// 为什么必须异步（本轮实测，不是推测）：
//   · 一次宿主快照 = PrintWindow(全屏) + 9MB 拷贝 + 裁剪模糊 = **40–55ms**；
//   · 同步放在展开路径里，把 `--test-widget` 的「展开时长 ≈500ms」打成 **358ms**
//     （下界 375 ⇒ 红），帧数 24→20；拖动时更是每条鼠标消息卡一次；
//   · ⇒ 抓帧搬到工作线程：UI 线程只 `Request()`（立即返回），抓完 PostMessage，
//     UI 线程 `Take()` 取结果并重画。
//
// 纪律：
//   · 工作线程**不碰窗口/D2D/配置**，只做纯 CPU（PrintWindow + BlurBox3），
//     与 B7a-2 的抓帧线程同一口径；
//   · `Request` 会覆盖"还没开始"的旧请求；已经在跑的那次不打断，结果按 `gen` 丢弃
//     （拖动时连续请求 ⇒ 只落最后一帧，不会排队堆积）；
//   · 生命周期：FolderWindow 持有并 Stop()（join），线程里不捕获 FolderWindow。

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "ui/DesktopBackdrop.h"

namespace mf {

class DesktopBackdropService {
 public:
  DesktopBackdropService() = default;
  ~DesktopBackdropService();
  DesktopBackdropService(const DesktopBackdropService&) = delete;
  DesktopBackdropService& operator=(const DesktopBackdropService&) = delete;

  // `notify`：完成时 PostMessage 的目标窗口；`msg`：消息号。失败返回 false。
  bool Start(HWND notify, UINT msg, std::wstring* err);
  void Stop();

  // 请求一次快照（非阻塞）。sigmaDip / saturate 与 DDA 路径同一份换算。
  void Request(const RECT& rect, float sigmaDip, float saturate, int dpi);
  // UI 线程：取走最近一次结果（没有新结果返回 false）
  bool Take(DesktopBackdropResult* out);

  bool pending() const { return pending_.load(std::memory_order_acquire); }

  // ---- D77b：交互闸 ----
  //   动画期间**禁止真抓**：`PrintWindow(Progman)` 会逼 DWM 重画整个桌面
  //   （冷启动一次实测 441ms，直接把展开动画打成 6 帧）。
  //   有缓存就退回"只裁剪"（1–3ms），没缓存就**放弃这次请求**（下次静止时再补）。
  void SetAnimating(bool on) { animating_.store(on, std::memory_order_release); }

  // ---- D77d：展开态**不再刷新全屏原图** ----
  //   为什么（实测）：全屏 PrintWindow 与任何动画并行都会抢 DWM（84ms 一次，展开掉 5–6 帧）。
  //   间隔 4s 的刷新必然随机撞上某次展开/收起 ⇒ 关掉"展开期间刷新"，
  //   展开时只用已有原图重裁（壁纸不会自己变；图标变了等收起再刷新）。
  void SetExpanded(bool on) { expanded_.store(on, std::memory_order_release); }
  uint64_t completed() const { return completed_.load(std::memory_order_relaxed); }
  uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
  // 2026-10-28（P0-3）：`lastMs_` 原先是被 mu_ 保护、却**无锁读**的 double ⇒ 数据竞争。
  //   统一成 atomic（与 completed_/dropped_ 同一口径）。
  double lastMs() const { return lastMs_.load(std::memory_order_relaxed); }

 private:
  void Loop();

  HWND notify_ = nullptr;
  UINT msg_ = 0;

  std::thread th_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  bool quit_ = false;
  bool hasJob_ = false;

  RECT want_{};
  float sigma_ = 0.0f;
  float sat_ = 1.0f;
  int dpi_ = 96;
  uint64_t gen_ = 0;          // 最新请求代号

  DesktopBackdropResult result_;
  bool hasResult_ = false;

  std::atomic<bool> pending_{false};
  std::atomic<bool> animating_{false};
  std::atomic<bool> expanded_{false};
  std::atomic<uint64_t> completed_{0};
  std::atomic<uint64_t> dropped_{0};
  std::atomic<double> lastMs_{0.0};

  // ---- 全屏原图缓存（D77b）----
  //   `PrintWindow(Progman)` 会逼 DWM 重画整个桌面（实测能把展开动画打到 803ms），
  //   所以只在"缓存过期(4s) / 覆盖不到请求区 / 首次"时才真正抓全屏；
  //   其余请求只做裁剪+模糊（1–3ms，纯 CPU，不碰 DWM）。
  // 2026-10-28（P0-3）：改成 **shared_ptr<const>** —— 工作线程在锁内只拷一份指针，
  //   裁剪+模糊**在锁外**做（`CropBlurBackdrop` 要 3–8ms，持锁期间 UI 线程的
  //   `Request()`/`Take()` 会被整段阻塞：拖动时表现为"玻璃偶发一顿"）。
  //   发布后对象不再修改 ⇒ 锁外读天然安全。
  std::shared_ptr<const DesktopBackdropResult> full_;
  double fullMs_ = -1.0e9;
  std::atomic<uint64_t> fullCaptures_{0};
  std::atomic<uint64_t> fullHits_{0};
 public:
  // 诊断：全屏抓了几次 / 命中缓存几次（门禁与日志用）
  uint64_t fullCaptures() const { return fullCaptures_.load(std::memory_order_relaxed); }
  uint64_t fullHits() const { return fullHits_.load(std::memory_order_relaxed); }
};

}  // namespace mf
