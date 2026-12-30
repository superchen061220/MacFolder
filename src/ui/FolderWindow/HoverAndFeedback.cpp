#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include "shell/ProcessWatcher.h"
#include "ui/BubbleWindow.h"
#include "ui/Theme.h"
#include <windowsx.h>

namespace mf {
using namespace folder_detail;

// ---- B7b-2（2026-10-24）：悬停 / 按压 ----
//   为什么用**命中表**而不是自己算格子：展开态的格子矩形只有 LayoutEngine 知道，
//   而 `HitTestPart` 已经承担了「动画期只认当前玻璃」「圆角/面板口径」这些既有语义。
//   自己再算一遍 = 两处必然分叉（KI-102 同族）。
void FolderWindow::EnsureMicroAnim() {
  if (!hwnd_ || !expanded_) return;
  if (!microAnimActive_) {
    microAnimActive_ = true;
    microAnimLastMs_ = anim_.Now();
    SetTimer(hwnd_, kMicroAnimTimerId, kMicroAnimMs, nullptr);
  }
}

void FolderWindow::StopMicroAnim() {
  if (microAnimActive_ && hwnd_) {
    KillTimer(hwnd_, kMicroAnimTimerId);
  }
  microAnimActive_ = false;
}

void FolderWindow::StepMicroAnim() {
  if (!hwnd_ || !expanded_ || drag_.active || idrag_.active) {
    StopMicroAnim();
    return;
  }
  const double now = anim_.Now();
  const float dt = (float)std::clamp((now - microAnimLastMs_) * 0.001, 0.004, 0.033);
  microAnimLastMs_ = now;

  bool dirty = false;
  // 1. 悬停渐入
  const float hoverTarget = (hoverIndex_ >= 0) ? 1.0f : 0.0f;
  if (std::fabs(hoverAlpha_ - hoverTarget) > 0.004f) {
    const float k = 1.0f - std::exp(-dt * 24.0f);
    hoverAlpha_ += (hoverTarget - hoverAlpha_) * k;
    if (std::fabs(hoverAlpha_ - hoverTarget) <= 0.004f) hoverAlpha_ = hoverTarget;
    dirty = true;
  } else {
    hoverAlpha_ = hoverTarget;
  }

  // 2. 按压轻缩 + 松手阻尼弹簧回弹
  if (pressIndex_ >= 0) {
    constexpr float kPressTarget = 0.94f;
    pressAnimIndex_ = pressIndex_;
    pressScaleVel_ = 0.0f;
    if (std::fabs(pressScale_ - kPressTarget) > 0.002f) {
      const float k = 1.0f - std::exp(-dt * 28.0f);
      pressScale_ += (kPressTarget - pressScale_) * k;
      if (std::fabs(pressScale_ - kPressTarget) <= 0.002f) pressScale_ = kPressTarget;
      dirty = true;
    } else {
      pressScale_ = kPressTarget;
    }
  } else if (pressAnimIndex_ >= 0) {
    const float acc = -520.0f * (pressScale_ - 1.0f) - 34.0f * pressScaleVel_;
    pressScaleVel_ += acc * dt;
    pressScale_ = std::clamp(pressScale_ + pressScaleVel_ * dt, 0.90f, 1.04f);
    dirty = true;
    if (std::fabs(pressScale_ - 1.0f) < 0.0025f && std::fabs(pressScaleVel_) < 0.015f) {
      pressScale_ = 1.0f;
      pressScaleVel_ = 0.0f;
      pressAnimIndex_ = -1;
    }
  }

  // 3. 克制的边缘随动镜面光向
  if (std::fabs(lightShiftDeg_ - lightShiftTarget_) > 0.08f) {
    const float k = 1.0f - std::exp(-dt * 12.0f);
    lightShiftDeg_ += (lightShiftTarget_ - lightShiftDeg_) * k;
    if (std::fabs(lightShiftDeg_ - lightShiftTarget_) <= 0.08f) {
      lightShiftDeg_ = lightShiftTarget_;
    }
    dirty = true;
  } else {
    lightShiftDeg_ = lightShiftTarget_;
  }

  const bool settled =
      (std::fabs(hoverAlpha_ - hoverTarget) <= 0.004f) &&
      (pressIndex_ < 0 && pressAnimIndex_ < 0) &&
      (std::fabs(lightShiftDeg_ - lightShiftTarget_) <= 0.08f);
  if (settled) {
    StopMicroAnim();
  }
  if (dirty && !anim_.running()) {
    RelayoutAndRedraw();
  }
}

void FolderWindow::UpdateHover(POINT clientPt) {
  if (!hwnd_ || !expanded_ || drag_.active || idrag_.active) {
    // B7b-3b：收起 / 拖动中不该留一个"待弹"的名称提示（否则它会在别的时候弹出来）
    if (tipCell_ >= 0) CancelNameTip();
    return;
  }
  POINT p = clientPt;
  ClientToScreen(hwnd_, &p);
  if (!trackingLeave_) {
    // 只在"进入"时注册一次 TME_LEAVE：否则每帧一条，WM_MOUSELEAVE 会刷爆消息队列
    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
    if (TrackMouseEvent(&tme)) trackingLeave_ = true;
  }
  // 随指针相对面板中心的位置微调边缘高光重心（液态玻璃连续流光 ±22°）
  if (layout_.panel.right > layout_.panel.left && layout_.panel.bottom > layout_.panel.top) {
    const float cx = 0.5f * (float)(layout_.panel.left + layout_.panel.right);
    const float cy = 0.5f * (float)(layout_.panel.top + layout_.panel.bottom);
    const float hw = std::max(1.0f, 0.5f * (float)(layout_.panel.right - layout_.panel.left));
    const float hh = std::max(1.0f, 0.5f * (float)(layout_.panel.bottom - layout_.panel.top));
    const float nx = std::clamp(((float)p.x - cx) / hw, -1.0f, 1.0f);
    const float ny = std::clamp(((float)p.y - cy) / hh, -1.0f, 1.0f);
    lightShiftTarget_ = std::clamp(nx * 18.0f - ny * 8.0f, -22.0f, 22.0f);
    if (std::fabs(lightShiftTarget_ - lightShiftDeg_) > 0.15f) {
      EnsureMicroAnim();
    }
  }
  int idx = -1;
  const HitPart part = HitTestPart(p, &idx);
  const int want = (part == HitPart::Cell && IsPointInCellContent(idx, p)) ? idx : -1;
  if (want == hoverIndex_) return;
  const int prevHover = hoverIndex_;
  hoverIndex_ = want;
  if (want >= 0) {
    hoverAlpha_ = (prevHover < 0) ? 0.55f : 0.45f;
    EnsureMicroAnim();
  } else {
    hoverAlpha_ = 0.0f;
  }
  // ---- B7b-3b（2026-10-28）：名称提示随悬停走 ----
  //   已经弹出来的那一张先撤掉（换格了，位置/内容都变了）；反馈 toast 不归这里管。
  if (!toastActive_ && bubble_ && bubble_->visible()) bubble_->Hide();
  // 再判"新格子的名字是否需要提示"（未截断的格子根本不起定时器）
  if (want >= 0) {
    ArmNameTip(want);
  } else {
    CancelNameTip();
  }
  RelayoutAndRedraw();   // ULW 只有"重画"才会把高光送上去（没有局部失效机制）
}

void FolderWindow::ClearHoverAndPress() {
  const bool hadMicro =
      microAnimActive_ || pressAnimIndex_ >= 0 ||
      std::fabs(pressScale_ - 1.0f) > 0.001f ||
      std::fabs(lightShiftDeg_) > 0.05f || std::fabs(lightShiftTarget_) > 0.05f;
  StopMicroAnim();
  hoverAlpha_ = 0.0f;
  pressAnimIndex_ = -1;
  pressScale_ = 1.0f;
  pressScaleVel_ = 0.0f;
  lightShiftDeg_ = 0.0f;
  lightShiftTarget_ = 0.0f;
  if (hoverIndex_ < 0 && pressIndex_ < 0 && !hadMicro) return;
  hoverIndex_ = -1;
  pressIndex_ = -1;
  // B7b-3b：鼠标离开面板 ⇒ 撤掉名称提示（已弹出的那张也一起收）
  CancelNameTip();
  if (!toastActive_ && bubble_ && bubble_->visible()) bubble_->Hide();
  RelayoutAndRedraw();
}

// ===========================================================================
// B7b-3b（2026-10-28）：名称 tooltip 的**策略**（纯函数，供门禁断言）
// ===========================================================================
// 为什么这也要抽纯函数：产品的判定分散在"悬停 / 定时器 / 动画状态"三处，
//   而探针没法可靠地在真实 600ms 悬停上断言（要么引入不确定等待，要么注入光标 ——
//   后者违反"不注入真实输入"的既有纪律）。把**判定**抽出来，探针就能确定性覆盖四种组合。
bool FolderWindow::ShouldShowNameTip(bool expanded, bool animating, bool truncated) {
  // 三条同时成立才弹：
  //   ① 展开态（收起态没有"条目名"这个概念，只有块下标签 —— 那个标签本来就完整）；
  //   ② 没在动画（形变期几何每帧在变，气泡会追着格子跑；而且此时用户根本没停下来看）；
  //   ③ 名字真的被截断（不截断还弹一条一模一样的提示 = 噪声）。
  return expanded && !animating && truncated;
}

std::wstring FolderWindow::DisplayNameForIndex(int idx) const {
  if (idx < 0) return std::wstring();
  if ((size_t)idx < model_.size()) {
    const b5::Item& it = model_[(size_t)idx];
    return it.display.empty() ? b5::DisplayNameFor(it) : it.display;
  }
  // B4 的 SetItems 路径（探针与"没有 B5 模型"的窗口）
  if ((size_t)idx < items_.size()) return items_[(size_t)idx].name;
  return std::wstring();
}

bool FolderWindow::CellRectScreen(int cell, RECT* out) const {
  if (!out || !expanded_ || cell < 0 || cell >= layout_.itemsOnPage || cell >= layout_.cellCount) {
    return false;
  }
  *out = layout_.cells[cell];
  return (out->right > out->left && out->bottom > out->top);
}

void FolderWindow::ArmNameTip(int cell) {
  CancelNameTip();
  if (!hwnd_ || cell < 0) return;
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return;
  RECT cellRect{};
  if (!CellRectScreen(cell, &cellRect)) return;
  const std::wstring name = DisplayNameForIndex(idx);
  if (name.empty()) return;
  const bool truncated = renderer_.NameTruncatedInCell(
      name, (int)(cellRect.right - cellRect.left), (int)(cellRect.bottom - cellRect.top), dpi_);
  if (!ShouldShowNameTip(expanded_, anim_.running(), truncated)) return;
  tipCell_ = cell;
  SetTimer(hwnd_, kNameTipTimerId, kNameTipDelayMs, nullptr);
}

void FolderWindow::FireNameTip() {
  if (hwnd_) KillTimer(hwnd_, kNameTipTimerId);
  const int cell = tipCell_;
  if (cell < 0) return;
  // 到点后再确认一次"世界没变"：用户可能在这 600ms 里移开/收起/开始拖/翻页。
  if (!expanded_ || anim_.running() || hoverIndex_ != cell || drag_.active || idrag_.active) {
    CancelNameTip();
    return;
  }
  const int idx = CellToItemIndex(cell);
  const std::wstring name = DisplayNameForIndex(idx);
  RECT cellRect{};
  if (name.empty() || !CellRectScreen(cell, &cellRect)) {
    CancelNameTip();
    return;
  }
  const POINT mid{(cellRect.left + cellRect.right) / 2, (cellRect.top + cellRect.bottom) / 2};
  const RECT work = mf::WorkAreaForPoint(mid);
  // 文本上限 = 工作区宽的 55%：再长就截断（气泡里带省略号，但比面板里能多看到 1~2 个字），
  //   超过这个宽度的名字基本都是完整路径被当成名字了。
  const int maxTextW = (int)((double)(work.right - work.left) * 0.55);
  tipCell_ = -1;
  // 决策层证据（探针读；窗口不可见时**只**记这个，不真的弹 —— 否则测试期间会满屏弹窗）
  tooltipText_ = name;
  ++tipFireCount_;
  Log::Info(L"B7b-3b: 名称提示 → " + name);
  if (!IsWindowVisible(hwnd_)) return;
  if (!bubble_) bubble_ = std::make_unique<BubbleWindow>();
  // 悬停提示**不抢反馈的位**：若刚刚弹过一条 toast（1.2~2.4s），这段时间里不弹 tooltip。
  if (toastActive_) return;
  bubble_->Show(renderer_, name, cellRect, work, dpi_, maxTextW, contentDark_);
}

void FolderWindow::CancelNameTip() {
  if (hwnd_) KillTimer(hwnd_, kNameTipTimerId);
  tipCell_ = -1;
}

void FolderWindow::HideBubbles() {
  CancelNameTip();
  if (hwnd_) KillTimer(hwnd_, kBubbleHideTimerId);
  toastActive_ = false;
  if (bubble_) bubble_->Hide();
}

void FolderWindow::ShowFeedback(const std::wstring& text, const RECT& anchorScreen, UINT holdMs) {
  if (text.empty() || !hwnd_) return;
  // 反馈**抢占**气泡：名称提示在这段时间里没有意义（用户刚点了某个格子，注意力在那里）
  CancelNameTip();
  feedbackText_ = text;   // 决策层证据（覆盖式：只有最后一条有意义）
  toastActive_ = true;
  KillTimer(hwnd_, kBubbleHideTimerId);
  SetTimer(hwnd_, kBubbleHideTimerId, holdMs, nullptr);
  Log::Info(L"B7b-3c: 反馈 → " + text);
  if (!IsWindowVisible(hwnd_)) return;   // 无头路径（探针）：只记决策
  if (!bubble_) bubble_ = std::make_unique<BubbleWindow>();
  const POINT mid{(anchorScreen.left + anchorScreen.right) / 2,
                  (anchorScreen.top + anchorScreen.bottom) / 2};
  const RECT work = mf::WorkAreaForPoint(mid);
  const int maxTextW = (int)((double)(work.right - work.left) * 0.55);
  bubble_->Show(renderer_, text, anchorScreen, work, dpi_, maxTextW, contentDark_);
}

// ---- B7b-3（F7 / D19）：运行中指示点 ----
//   口径在 ProcessWatcher；这里只管"刷新时机"与"把结果落到渲染输入"。
void FolderWindow::SetRunningSet(std::set<std::wstring> runningExeNames) {
  if (runningExeNames == runningExe_) return;   // 没变化 ⇒ 不重绘（每 2s 一次，别白烧 GPU）
  runningExe_ = std::move(runningExeNames);
  bool changed = false;
  for (size_t i = 0; i < renderItems_.size() && i < items_.size(); ++i) {
    const std::wstring& path = items_[i].entryPath;
    const std::wstring track =
        items_[i].trackExe.empty() ? ProcessWatcher::TrackableExeName(path) : items_[i].trackExe;
    const bool run = ProcessWatcher::IsRunning(track, runningExe_);
    if (renderItems_[i].running != run) {
      renderItems_[i].running = run;
      changed = true;
    }
  }
  if (changed) RelayoutAndRedraw();
}

int FolderWindow::RefreshRunningNow() {
  // 同一 UI 线程多个窗口的 2s 定时器常在同一轮到期，共用刚采集的进程名。
  static thread_local std::set<std::wstring> names;
  static thread_local ULONGLONG sampledAt = 0;
  if (!sampledAt || GetTickCount64() - sampledAt >= 1500) {
    names = ProcessWatcher::Snapshot();
    sampledAt = GetTickCount64();
  }
  SetRunningSet(names);
  return RunningCount();
}

// ---- 2026-10-28（KI-231①）：生长动画期"点击排队"的策略（纯函数，见头文件）----
bool FolderWindow::ShouldQueueClickDuringGrow(bool expanded, bool running, AnimKind kind,
                                              double progress) {
  if (!expanded || !running) return false;
  if (kind != AnimKind::Expand) return false;   // 收起/翻页期不排队
  return progress >= 0.55;                      // 与 NameAlphaFor 的起亮位置对齐
}

int FolderWindow::RunningCount() const {
  int n = 0;
  for (const auto& r : renderItems_) {
    if (r.running) ++n;
  }
  return n;
}

void FolderWindow::StartProcessPolling() {
  if (!hwnd_ || processPolling_) return;
  processPolling_ = true;
  RefreshRunningNow();                                  // 展开那一刻先枚举一次（别等 2s）
  SetTimer(hwnd_, kProcessPollTimerId, kProcessPollMs, nullptr);
}

void FolderWindow::StopProcessPolling() {
  if (!processPolling_) return;
  processPolling_ = false;
  if (hwnd_) KillTimer(hwnd_, kProcessPollTimerId);
  // 收起后指示点不再可见，但状态位留着没意义 ⇒ 清空（下次展开立刻重算）
  if (!runningExe_.empty()) {
    runningExe_.clear();
    for (auto& r : renderItems_) r.running = false;
  }
}



void FolderWindow::SetThemeMode(const std::wstring& mode) {
  // 三档之外的值（含空串）按 auto：与 ConfigStore 的白名单口径一致（那边已把非法值回落成 auto）
  bool dark;
  if (mode == L"dark") dark = true;
  else if (mode == L"light") dark = false;
  else dark = SystemPrefersDarkApps();
  if (dark == contentDark_) return;
  contentDark_ = dark;
  // 纯内容色 ⇒ 不重订阅抓帧、不重建玻璃贴图，重排一次让静止态立即换色即可。
  RelayoutAndRedraw();
}

}  // namespace mf
