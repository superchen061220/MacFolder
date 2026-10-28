#pragma once
// MacFolder · ui/BubbleWindow.h
// B7b-3b / 3c（2026-10-28）：**自绘分层气泡** —— 名称 tooltip 与操作反馈（toast）共用一个窗口。
//
// 为什么不用系统 tooltip（TOOLTIP_CLASS）：
//   · 系统 tooltip 的窗口由 comctl32 拥有，**z 序我们控制不了** —— 挂件是置顶分层窗，
//     而 tooltip 只是普通 topmost 弹窗，遇到别家 topmost 窗（播放器、输入法候选）就被压住；
//   · 它不吃我们的深/浅主题与 DPI 规则（字号、内边距、圆角都是系统的）；
//   · 它没有"省略号截断 + 自适应宽度"这套我们已经在渲染器里做好的口径。
//
// 为什么"分层 + 点击穿透"：
//   · 分层（ULW）是为了**逐像素 alpha**（圆角外的像素必须真的透明，否则会有一圈黑角）；
//   · `WS_EX_TRANSPARENT` 是为了**不吃鼠标**：气泡经常正好压在条目/块上，
//     若它接受命中测试，用户会点到气泡而不是下面的条目（= 又一处"点了没反应"）。
//
// 生命周期：由 FolderWindow 惰性创建、随窗口销毁；**不抢焦点**（WS_EX_NOACTIVATE）。

#include <windows.h>

#include <string>

#include "ui/Renderer.h"

namespace mf {

class BubbleWindow {
 public:
  BubbleWindow() = default;
  ~BubbleWindow();
  BubbleWindow(const BubbleWindow&) = delete;
  BubbleWindow& operator=(const BubbleWindow&) = delete;

  // 幂等；hinst 只用于注册窗口类。
  bool Create(HINSTANCE hinst);
  void Destroy();
  bool created() const { return hwnd_ != nullptr; }

  // ---- 纯函数：气泡落位（**无窗口也能断言**）----
  //   规则（与 macOS 的 tooltip 一致，也是用户最容易预期的一条）：
  //     ① 默认在 anchor 正下方居中，与 anchor 留 gapPx 的缝；
  //     ② 下方放不下（超出工作区底）⇒ 翻到 anchor 上方；
  //     ③ 最后整体夹进工作区（左/右/上/下），**不越出屏幕**。
  //   ⚠ 返回的矩形可能比 (w,h) 小（气泡比工作区还宽时）—— 调用方按实际矩形出图即可。
  static RECT PlaceFor(const RECT& anchorScreen, int w, int h, const RECT& workArea, int gapPx);

  // 显示/就地更新。renderer 必须已 Init（与面板共用工厂）；dpi 决定字号与内边距。
  //   maxTextWidthPx = 0 ⇒ 不限制（超长文本会被屏宽夹住，见 FolderWindow 的调用点）。
  bool Show(Renderer& renderer, const std::wstring& text, const RECT& anchorScreen,
            const RECT& workArea, UINT dpi, int maxTextWidthPx, bool dark);
  void Hide();
  bool visible() const { return visible_; }

  // ---- 探针/断言 ----
  RECT rectForTest() const { return rect_; }
  HWND hwndForTest() const { return hwnd_; }
  BubbleMetrics metricsForTest() const { return metrics_; }

 private:
  // 窗口类注册（进程内只做一次；失败写日志、返回 false）
  static bool EnsureClass(HINSTANCE hinst);
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  // 把 CPU 缓冲送屏（ULW）。失败写日志、返回 false（不静默）。
  bool Present(const RenderSurface& s, const RECT& dst);
  void ReleaseUlw();

  HWND hwnd_ = nullptr;
  bool visible_ = false;
  RECT rect_{};
  BubbleMetrics metrics_{};

  // ULW 的 DC / DIB（按尺寸复用，与 FolderWindow::SubmitFrame 同口径）
  HDC screenDc_ = nullptr;
  HDC dibDc_ = nullptr;
  HBITMAP dibBmp_ = nullptr;
  HGDIOBJ dibOld_ = nullptr;
  void* dibBits_ = nullptr;
  int dibW_ = 0;
  int dibH_ = 0;
};

}  // namespace mf
