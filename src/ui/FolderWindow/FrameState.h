#pragma once
#include <windows.h>

namespace mf::folder_detail {
struct FrameTotals {
  double lastFrameMs = 0.0;  // 上一帧耗时（A3 帧时统计）
  long long framesInWindow = 0;
  long long overBudgetFrames = 0;
  double maxFrameMs = 0.0;
  double sumFrameMs = 0.0;      // 累计帧耗时（算平均；B7c 诊断"帧数被什么限制"）
  double sumIntervalMs = 0.0;   // 累计帧间隔
  double sumWorkMs = 0.0;       // 帧内**工作**耗时（不含 DwmFlush 等待）
  double sumFlushMs = 0.0;      // 帧内 **DwmFlush 等待**耗时（判"该削工作还是削等待"）
  // ---- B7c 热点拆分（2026-10-20）：把"工作"再拆成 渲染 与 ULW 提交 两段 ----
  //   为什么要拆：优化②（文本布局缓存）之后工作仍在 2.4~2.7ms，**不知道剩下的是谁**。
  //   继续盲改热点①/③ 等于赌。这两个字段只累计、只打日志，**不参与任何判据**（只读诊断）。
  double sumRenderMs = 0.0;     // 其中 Renderer::Render（D2D 绘制 + 取回像素）
  double sumSubmitMs = 0.0;     // 其中 CreateDIBSection + memcpy + UpdateLayeredWindow

  // ---- B7d 诊断（2026-10-20）：帧**与帧之间**的空隙去哪了 ----
  //   实测：帧耗时 8.5ms ≈ 一个刷新周期，但帧间隔 9.7~10.2ms ⇒ 每帧之间有 ~1.3ms 空隙。
  //   这两个字段把迭代切成"帧内(TickAnimation)"与"泵消息(Pump)"，定位空隙来源。
  //   只读诊断，不参与任何判据。
  double sumPumpMs = 0.0;       // PumpMessagesDuringAnimation 耗时
  double sumIterMs = 0.0;       // 整个 while 迭代耗时；迭代数 = framesInWindow
};

// Keep the public sample type and the buffer capacity defined by FolderWindow.
template<class FrameSample, int kMaxFrameSamples>
struct FrameTrace {
  long long intervalCount = 0;
  // 帧间隔统计（判"帧对齐到底有没有生效"；见 TickAnimation）
  double maxFrameIntervalMs = 0.0;
  double prevFrameStartMs = 0.0;
  bool hasPrevFrameStart = false;
  // ---- D54：逐帧节拍样本（供探针量"分布"；见 FrameSample 的说明）----
  FrameSample frameSamples[kMaxFrameSamples]{};
  int frameSampleCount = 0;
  // D54：节拍源计数（"WM_TIMER 唤醒时动画仍在跑"的次数；见 timerWakeDrivesForTest 的说明）
  int timerWakeDrives = 0;
  // ---- KI-179（D56）：WM_PAINT 的进度审计（见 paintHandledForTest 的说明）----
  int paintHandled = 0;              // WM_PAINT 被处理的次数
  double lastPaintProgress = -1.0;   // 本处**真正传给** UpdateLayeredContent 的进度
  // D57：其中"处理时动画确实仍在跑"的那一次（值 + 是否发生过）。见 paintDuringAnimForTest。
  bool paintDuringAnim = false;
  double paintProgressDuringAnim = -1.0;
  // KI-288：动画期 WM_PAINT 的"收到 / 跳过"两半（必须相等，见 paintDuringAnimCountForTest）
  int paintDuringAnimCount = 0;
  int paintSkippedDuringAnim = 0;
};

  // ---- B7c 热点③（2026-10-20）：ULW 提交用的 GDI 资源按**尺寸**复用 ----
  //   原先每帧 GetDC/CreateCompatibleDC/CreateDIBSection 各一次 + 三处删除。
  //   这些对象只在尺寸变化时重建；`UpdateLayeredWindow` 返回前会读走 memDC 内容，
  //   跨帧复用安全。**销毁窗口/析构时必须释放**（见 ReleaseSubmitResources）。
  //   ⚠ 所有权：三者都由本对象持有，非空即"已创建"。
struct SubmitSurface {
  HDC screenDc = nullptr;
  HDC dibDc = nullptr;
  HBITMAP dibBmp = nullptr;
  HGDIOBJ dibOld = nullptr;   // SelectObject 的前一个对象（销毁前必须选回）
  void* dibBits = nullptr;    // DIB 像素基址（CreateDIBSection 给出，归 bmp 所有）
  int dibW = 0;
  int dibH = 0;
  void Release(HWND hwnd);
};
}  // namespace mf::folder_detail
