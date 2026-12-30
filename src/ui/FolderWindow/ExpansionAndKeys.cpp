#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include "ui/LayoutEngine.h"
#include "capture/CaptureService.h"
#include <windowsx.h>

namespace mf {
using namespace folder_detail;

bool FolderWindow::SetExpanded(bool on) {
  if (fixedMode_ && !on) return false;
  if (expanded_ == on) return false;
  // B7b-2：状态切换先清悬停/按压（收起后条目不存在；展开后鼠标位置也已换坐标系）
  hoverIndex_ = -1;
  pressIndex_ = -1;
  // B7b-3b/3c：状态切换把气泡全收掉 —— 名称提示的锚点是"旧状态的格子"，
  //   反馈 toast 留在收起态也没有可读的上下文（用户已经在看别的了）。
  HideBubbles();
  // 2026-10-28（KI-231①）：收起 ⇒ 丢弃"排队待启动"的点击（否则它会在下一次动画结束时偷偷生效）
  ClearPendingLaunch();
  const RECT beforeRect = rect();   // B7a-2：展开前窗口（行程包围盒要用）
  expanded_ = on;
  // 状态切换时取消挂起的"折射强度重建"（收起后不应再抓帧）。
  KillTimer(hwnd_, kGlassTimerId);
  // 切片 4：状态切换交给动画推进（设计 §4；**2026-10-15 D30 起：展开 500ms / 收起 360ms**）。
  //   注意**不要在这里 RelayoutAndRedraw()** —— 那会让窗口瞬间跳到终态，动画就看不见了。
  //   首帧由 TickAnimation() 触发；若调用方不走消息循环（探针），它必须自己 Tick。
  // D58：判停要按"视觉行程（px）"，但**行程只能等重排之后才知道**（展开态包围盒是重排算出来的；
  //   Start 必须在前 —— 否则 RelayoutAndRedraw 会按 p=1 画终态、用户看到"先跳一下"）。
  //   ⇒ Start 用标称时长起步，重排完立刻补设行程（首次 Advance 之前，判停还没用过它）。
  // ---- 2026-11-03（KI-289）：**动画开始前**把本页图标解码完 ----
  //   为什么必须在这里（而不是让渲染器在帧里解）：`getIcon` 是同步 WIC 解码，单张 3~20ms；
  //   收起态 3×3 微预览只用得到 9 张，剩下的条目**第一次**被画到就是展开动画的第一帧
  //   ⇒ 那几帧一次性塞进 10~20 次解码 ⇒ 单帧 20~40ms ⇒ 一帧占 2~3 个刷新周期（用户看到"打开一抖"）。
  //   放这里的好处：窗口还停在收起态，用户看到的是块本身；这段耗时被"按下到开始动"吸收掉。
  //   ⚠ 只预热**本页**（`itemsOnPage`）：翻页另有 SetPage 路径，预热整本会是几十张解码。
  //   ⚠ 必须早于 `anim_.Start`：否则第一帧就可能已经先画了（预热就白做）。
  if (on) {
    const int perPage = (layout_.perPage > 0)
                            ? layout_.perPage
                            : (layout_.gridUsed.cols * layout_.gridUsed.rows);
    const int pageBase = (perPage > 0) ? (currentPage_ * perPage) : 0;
    const int avail = (perPage > 0 && pageBase < (int)renderItems_.size())
                          ? (std::min)(perPage, (int)renderItems_.size() - pageBase)
                          : 0;
    if (avail > 0) {
      std::vector<std::wstring> iconPaths;
      iconPaths.reserve((size_t)avail);
      for (int i = 0; i < avail; ++i) {
        iconPaths.push_back(renderItems_[(size_t)(pageBase + i)].iconPng);
      }
      const int n = renderer_.PrewarmIcons(iconPaths, (float)dpi_ / 96.0f);
      if (n > 0) {
        Log::Info(L"KI-289: 展开前预热图标 " + std::to_wstring(n) + L" 张（缓存共 " +
                  std::to_wstring(renderer_.iconCacheSizeForTest()) + L" 张）");
      }
    }
  }
  anim_.Start(on ? AnimKind::Expand : AnimKind::Collapse);
  if (desktopSvc_) {
    desktopSvc_->SetAnimating(true);                  // D77b：动画期间禁止真抓
    desktopSvc_->SetExpanded(on);                     // D77d：展开态不刷新全屏原图
  }
  // 窗口尺寸先落到目标包围盒（否则没有地方画中间态）
  RelayoutAndRedraw();
  if (on) {
    // B7a-2：按**整个行程**订阅（图标 → 面板）。挂件被 WDA 排除 ⇒ 自己移动不产生新帧，
    //   所以必须一次订够，再在帧里滑动取窗（见 CaptureService.h 文件头）。
    //   ⚠ G4 修复（2026-10-23）：收起态的**预热订阅**（MaybePrewarmBackdrop，区域只有
    //     收起块+边距 ≈236×158）还在 ⇒ StartBackdropCaptureLegacy 见 token 就跳过，
    //     背板永远停在预热区，展开玻璃采样大面积越界 clamp（实拍：玻璃右下透出锐利桌面）。
    //     ⇒ 订阅前先退订，保证区域是行程级。
    RECT travel = beforeRect;
    travel.left = std::min({travel.left, layout_.widget.left, layout_.panel.left});
    travel.top = std::min({travel.top, layout_.widget.top, layout_.panel.top});
    travel.right = std::max({travel.right, layout_.widget.right, layout_.panel.right});
    travel.bottom = std::max({travel.bottom, layout_.widget.bottom, layout_.panel.bottom});
    StopBackdropCapture();
    StartBackdropCapture(travel);
  }
  // D58：重排之后 `layout_` 才是**本次状态**的包围盒 ⇒ 此刻才算得出正确的视觉行程。
  anim_.SetVisualRangePx(TravelPx());
  // 设计 §7.6：展开时按需去掉 NOACTIVATE 以接收键盘；收起即恢复。
  //   固定模式下保持桌面层常驻，不抢焦点、不挂 captureFallback_。
  LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
  if (on && !fixedMode_) ex &= ~(LONG_PTR)WS_EX_NOACTIVATE;
  else ex |= (LONG_PTR)WS_EX_NOACTIVATE;
  SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
  // ⚠ 摘掉 NOACTIVATE **只是允许**被激活，它本身**不会**让窗口变成激活态 ——
  //   这正是"展开后点别处不收起 / 键盘完全无效"的根因（2026-10-14 日志实证）。
  //   必须显式激活；激活被系统拒绝时走 SetCapture 兜底（两条路都覆盖"面板外点击"）。
  if (on && !fixedMode_) PrepareForInteraction();
  else ReleaseInteraction();
  // B7b-3（F7）：展开即开始 2s 轮询运行中状态，收起即停（UI-v8 §11.2「静止停止」）
  if (on) StartProcessPolling();
  else StopProcessPolling();
  // 动画帧定时器：只在动画期间存在（设计 §7.8）。
  // ⚠ 2026-10-15（B7c 帧节拍实验）：请求 **1ms** 而不是 16ms。原因（实测）：
  //   `SetTimer` 的**实际**节拍受系统定时器粒度限制（本机默认 ≈15.6ms），而请求值会被
  //   **量化到粒度的整数倍** —— 请求 16ms ⇒ 实际落到 ~31.2ms（两个粒度周期），
  //   再叠加 TickAnimation 内的 DwmFlush ⇒ 明文实测**平均间隔 26.7–31.5ms、只出 10–11 帧**。
  //   请求 1ms 则每个粒度周期都会到期（≈15.6ms），且 WM_TIMER 是**合并**消息
  //   （队列里已有就不再入队）⇒ 不会灌爆消息队列；单帧工作只有 ~9.4ms < 15.6ms，
  //   于是节拍由"定时器粒度"给出、恰好接近一个刷新周期 ⇒ 帧数向 18（60fps）靠拢。
  //   本改动**不动**系统定时器分辨率（不用 `timeBeginPeriod`），动画结束即 KillTimer。
  ResetFrameStats();
  ResetFrameIntervalStats();
  // ---- D57：**先点火，再挂兜底定时器** ----
  //   顺序有讲究：先 Post 再 SetTimer ⇒ 循环启动时定时器已挂好、又还没到期，
  //   循环入口的 KillTimer 能可靠摘掉它（反之若先 SetTimer 后 Post，结果相同，
  //   但"Post 失败时还有定时器"这个兜底只在 Post 之后才成立，故按此序写）。
  if (!PostMessageW(hwnd_, kAnimKickMsg, 0, 0)) {
    Log::Warn(std::wstring(L"FolderWindow: 点火消息投递失败 err=") +
              std::to_wstring(GetLastError()) + L" —— 退回定时器节拍");
  }
  SetTimer(hwnd_, kAnimTimerId, kAnimTimerMs, nullptr);
  Log::Info(std::wstring(L"FolderWindow: 展开态 → ") + (on ? L"展开" : L"收起") +
            L" 包围盒=" + std::to_wstring(layout_.widget.right - layout_.widget.left) + L"x" +
            std::to_wstring(layout_.widget.bottom - layout_.widget.top));
  return true;
}

double FolderWindow::PagePosition(double progress) const {
  if (!anim_.running() || anim_.kind() != AnimKind::Page) return currentPage_;
  return pageStart_ + (currentPage_ - pageStart_) * std::clamp(progress, 0.0, 1.0);
}

bool FolderWindow::SetPage(int page) {
  int p = page;
  if (layout_.pageCount > 0) p = std::clamp(p, 0, layout_.pageCount - 1);
  else p = 0;
  if (p == currentPage_) return false;
  pageStart_ = PagePosition(anim_.progress());
  // Animator 对同种动画的 Start 去重。先记录当前视觉位置再重启计时。
  if (anim_.running() && anim_.kind() == AnimKind::Page) anim_.Stop();
  currentPage_ = p;
  focusedCell_ = -1;
  // B7b-2：翻页后格子已经换了一批 ⇒ 悬停/按压索引失效（不清会高亮到同名格号的另一条）
  hoverIndex_ = -1;
  pressIndex_ = -1;
  // B7b-3b：翻页同理 —— 待弹的提示属于"上一页的那一格"，必须撤掉（已弹出的那张也收）
  CancelNameTip();
  if (!toastActive_ && bubble_) bubble_->Hide();
  // ---- 2026-10-21：生长/收缩中翻页，先把生长**落定** ----
  //   否则 `Start(Page)` 改掉 kind 之后，`RelayoutAndRedraw` 不再走 AnimatedWidgetRect，
  //   窗口会被直接设成"当前状态的终态包围盒"（展开→275×275、收起→95×95）——
  //   从中间尺寸一步跳过去，同时生长动画被静默取消（用户上报的"翻页时抽一下"）。
  //   现在语义明确：本次生长立即完成（progress=1），翻页从终态开始。
  if (anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse ||
       anim_.kind() == AnimKind::Resize)) {
    anim_.Stop();   // running=false、progress=1；kind 由下面的 Start(Page) 覆盖
  }
  {
    const int perPage = (layout_.perPage > 0)
                            ? layout_.perPage
                            : (layout_.gridUsed.cols * layout_.gridUsed.rows);
    const int pageBase = (perPage > 0) ? (currentPage_ * perPage) : 0;
    const int avail = (perPage > 0 && pageBase < (int)renderItems_.size())
                          ? (std::min)(perPage, (int)renderItems_.size() - pageBase)
                          : 0;
    if (avail > 0) {
      std::vector<std::wstring> iconPaths;
      iconPaths.reserve((size_t)avail);
      for (int i = 0; i < avail; ++i) {
        iconPaths.push_back(renderItems_[(size_t)(pageBase + i)].iconPng);
      }
      renderer_.PrewarmIcons(iconPaths, (float)dpi_ / 96.0f);
    }
  }
  anim_.Start(AnimKind::Page);   // 翻页 220ms（设计 §3 满员行）
  RelayoutAndRedraw();
  ResetFrameStats();             // 同上：每次动画从零统计（B7c 帧诊断）
  ResetFrameIntervalStats();
  // D57：翻页同样走"点火消息"（理由见 SetExpanded 处注释）
  PostMessageW(hwnd_, kAnimKickMsg, 0, 0);
  SetTimer(hwnd_, kAnimTimerId, kAnimTimerMs, nullptr);
  return true;
}

void FolderWindow::OnKeyDown(WPARAM vk) {
  // 设计-v4 §3 键盘行（原 A21，已并入本批自检）：
  //   Esc 收起；1-9 启动**当前页**第 N 项；PageUp/PageDown 或 ←/→ 翻页；Enter 启动聚焦项。
  // ⚠ 不用全局钩子（附录 C 第 1 条）：全靠窗口消息；展开态由 §7.6 允许的
  //   "临时去掉 WS_EX_NOACTIVATE" 拿到键盘焦点（见 SetExpanded）。
  // ---- 2026-10-21：生长/收缩期间**只放行 Esc** ----
  //   ① 条目启动（1-9 / Enter）用的是**终态格位**，而画面还在缩放 ⇒ 用户看到的
  //      与"被启动的那一项"不是同一个东西（与命中测试同一条缺陷的键盘侧）；
  //   ② 翻页会让窗口立刻落定到终态（见 SetPage 的守卫），按一下就是一次跳变。
  //   动画只有 360~500ms，等它结束再响应是更稳的语义。
  if (anim_.running() && (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse) &&
      vk != VK_ESCAPE) {
    return;
  }
  switch (vk) {
    case VK_ESCAPE:
      if (expanded_ && !fixedMode_) {
        Log::Info(L"FolderWindow: Esc → 收起");
        SetExpanded(false);
      }
      return;

    case VK_PRIOR:   // PageUp
    case VK_LEFT:
      Log::Info(L"FolderWindow: 翻到上一页");
      SetPage(currentPage_ - 1);
      return;

    case VK_NEXT:    // PageDown
    case VK_RIGHT:
      Log::Info(L"FolderWindow: 翻到下一页");
      SetPage(currentPage_ + 1);
      return;

    // ---- B5：Ctrl+Z 撤销（F6 / D17）----
    //   ⚠ winuser.h 没有 VK_Z 常量（只有 VK_A..VK_Z 那批里的少数字母并没有全给），
    //   实测直接用 VK_Z 是 C2065 未声明标识符。字母键的码值就是其大写字符本身的 ASCII。
    case 'Z':
      if (GetKeyState(VK_CONTROL) < 0) {
        Log::Info(L"FolderWindow: Ctrl+Z → 撤销");
        Undo();
        return;
      }
      return;

    case VK_RETURN:
      if (expanded_ && focusedCell_ >= 0 && focusedCell_ < layout_.itemsOnPage) {
        // B5：Enter 真正启动（改前只记日志、注释写"真启动归 B5"）
        LaunchCell(focusedCell_, false);
      }
      return;

    default:
      break;
  }

  // 1-9：启动当前页第 N 项（FD-12：4×4/5×4 多页时只对应当前页，跨页靠翻页键）
  if (vk >= '1' && vk <= '9') {
    const int n = (int)(vk - '1');
    if (expanded_ && n < layout_.itemsOnPage) {
      focusedCell_ = n;
      // B5：真正启动（改前只记 lastActivated_、注释写"真启动归 B5"）
      LaunchCell(n, false);
    }
  }
}

void FolderWindow::ToggleExpand() {
  if (fixedMode_) return;
  lastToggleTick_ = GetTickCount64();
  SetExpanded(!expanded_);
}

bool FolderWindow::SetFixedMode(bool on, bool immediate) {
  if (!hwnd_) {
    const bool changed = (fixedMode_ != on);
    fixedMode_ = on;
    expanded_ = on;
    return changed;
  }
  if (fixedMode_ == on) {
    if (on && !IsWindowVisible(hwnd_)) {
      ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }
    if (on && !expanded_) {
      if (immediate) {
        anim_.Stop();
        KillTimer(hwnd_, kAnimTimerId);
        expanded_ = true;
        if (desktopSvc_) {
          desktopSvc_->SetAnimating(false);
          desktopSvc_->SetExpanded(true);
        }
        RelayoutAndRedraw();
        RECT travel = layout_.widget;
        travel.left = (std::min)(travel.left, layout_.panel.left);
        travel.top = (std::min)(travel.top, layout_.panel.top);
        travel.right = (std::max)(travel.right, layout_.panel.right);
        travel.bottom = (std::max)(travel.bottom, layout_.panel.bottom);
        StopBackdropCapture();
        StartBackdropCapture(travel);
        StartProcessPolling();
      } else {
        SetExpanded(true);
      }
    }
    return false;
  }

  // 切换模式前先取消任何进行中的窗口拖动或内部排序拖动，避免遗留捕获或旧拖动状态
  if (drag_.active) {
    drag_.active = false;
    drag_.moved = false;
    drag_.panelDrag = false;
  }
  if (idrag_.active) {
    CancelInternalDrag();
  }
  SyncCapture();

  fixedMode_ = on;
  if (on) {
    if (!IsWindowVisible(hwnd_)) {
      ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }
    // 进入固定模式：保持桌面层常驻，释放窗外点击捕获兜底并保留 WS_EX_NOACTIVATE
    ReleaseInteraction();
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    ex |= (LONG_PTR)WS_EX_NOACTIVATE;
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);

    if (!expanded_ || (anim_.running() && anim_.kind() == AnimKind::Collapse)) {
      if (immediate) {
        hoverIndex_ = -1;
        pressIndex_ = -1;
        HideBubbles();
        ClearPendingLaunch();
        anim_.Stop();
        KillTimer(hwnd_, kAnimTimerId);
        KillTimer(hwnd_, kGlassTimerId);
        expanded_ = true;
        std::vector<std::wstring> iconPaths;
        iconPaths.reserve((size_t)(layout_.itemsOnPage > 0 ? layout_.itemsOnPage : 0));
        const int pageBase = currentPage_ * (layout_.perPage > 0 ? layout_.perPage : 0);
        for (int i = 0; i < layout_.itemsOnPage; ++i) {
          const int idx = pageBase + i;
          if (idx >= 0 && idx < (int)renderItems_.size()) {
            iconPaths.push_back(renderItems_[(size_t)idx].iconPng);
          }
        }
        renderer_.PrewarmIcons(iconPaths, (float)dpi_ / 96.0f);
        if (desktopSvc_) {
          desktopSvc_->SetAnimating(false);
          desktopSvc_->SetExpanded(true);
        }
        RelayoutAndRedraw();
        RECT travel = layout_.widget;
        travel.left = (std::min)(travel.left, layout_.panel.left);
        travel.top = (std::min)(travel.top, layout_.panel.top);
        travel.right = (std::max)(travel.right, layout_.panel.right);
        travel.bottom = (std::max)(travel.bottom, layout_.panel.bottom);
        StopBackdropCapture();
        StartBackdropCapture(travel);
        StartProcessPolling();
      } else {
        if (anim_.running() && anim_.kind() == AnimKind::Collapse) {
          anim_.Stop();
          KillTimer(hwnd_, kAnimTimerId);
          expanded_ = false;
        }
        SetExpanded(true);
      }
    } else {
      StartProcessPolling();
      RelayoutAndRedraw();
    }
    Log::Info(L"FolderWindow: 切换为固定模式（大面板常驻桌面）");
    return true;
  }

  // 退出固定模式 → 缩放模式：收起回桌面小图标（若当前为展开态）
  if (expanded_) {
    if (immediate) {
      hoverIndex_ = -1;
      pressIndex_ = -1;
      HideBubbles();
      ClearPendingLaunch();
      anim_.Stop();
      KillTimer(hwnd_, kAnimTimerId);
      KillTimer(hwnd_, kGlassTimerId);
      expanded_ = false;
      if (desktopSvc_) {
        desktopSvc_->SetAnimating(false);
        desktopSvc_->SetExpanded(false);
      }
      LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
      ex |= (LONG_PTR)WS_EX_NOACTIVATE;
      SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
      ReleaseInteraction();
      StopProcessPolling();
      StopBackdropCapture();
      RelayoutAndRedraw();
    } else {
      SetExpanded(false);
    }
  }
  Log::Info(L"FolderWindow: 切换为缩放模式");
  return true;
}

void FolderWindow::FocusForHotkey() {
  if (!hwnd_) return;
  if (!IsWindowVisible(hwnd_)) {
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  }
  SetWindowPos(hwnd_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  // 临时聚焦以支持 1-9 / 翻页键盘操作，绝不挂 captureFallback_，也不触发收起。
  SetForegroundWindow(hwnd_);
  SetFocus(hwnd_);
  Log::Info(L"FolderWindow: 固定模式热键聚焦面板（不收起）");
}

}  // namespace mf
