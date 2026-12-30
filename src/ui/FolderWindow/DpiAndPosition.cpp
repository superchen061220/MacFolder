#include "ui/FolderWindow.h"
#include "config/ConfigStore.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include "ui/DesktopGrid.h"
#include "ui/LayoutEngine.h"

namespace mf {
using namespace folder_detail;

namespace folder_detail {
// ---- D54：这里**曾经**有 `SampleCompositionRefresh()`（取 `cRefresh` 当"上屏保持帧数"）----
//   ⚠⚠ 它是**假判据**，已删除，留痕以免后人再造一遍：
//     原本的推导看起来无懈可击 —— 帧 i 采样到合成计数 R_i，则"画面 i 被显示几个刷新周期"
//     = R_{i+1} − R_i。但**门禁 0 的反向破坏**（把节拍退回 WM_TIMER）下它**恒为 1、断言全绿**
//     ⇒ 该判据测不出被测缺陷。独立探针查明原因：**`cRefresh` 是按需合成计数，不是 vblank 计数**
//     （桌面静止 300ms 只涨 1；紧循环 DwmFlush×30 = 243ms 也只涨 1）⇒ 它只在"我们提交了新内容"
//     时 +1，与"上一张被显示了多久"无关。
//     证据/复现：`tools/recheck/d54-composition-counter.cpp`（ASCII-only，见其头部说明）
//     + `docs/evidence/D54F-composition-counter-*.log`。
//   现改用**发帧间隔分布**（间隔 > 1.5 个刷新周期 ⇒ 上一张必然被显示了 ≥2 个周期），见探针 EvalPacing。

// ---- D54：DWM 合成刷新周期（ms）的**产品侧唯一实现**在匿名命名空间之外 ----
//   （成员函数定义必须出现在**包围**其类命名空间的命名空间里，`mf::<anon>` 并不包围 `mf`；
//     放进匿名命名空间 MSVC 常能编过，但不合规 —— 不留这种坑。见 Create 之前的定义。）

// 把"图标锚点"夹进工作区 —— **拖动时唯一缺的那条屏幕边界约束**。
// 为什么必须有（用户试用实测）：拖动只改了 lastPos_，而 LayoutEngine 只避让**面板**，
//   从不约束**图标本身** ⇒ 图标可以被拖到屏幕外（日志实证：图标 bottom=1257 而工作区底=1200），
//   于是"拖到底部再展开"看起来像"没有屏幕边界概念"。
// 语义：图标必须**完整可见**才能被再次点到；这是"可再操作性"的底线，不是审美偏好。
POINT ClampAnchorToWorkArea(POINT pos, int iconPx, const RECT& work) {
  POINT out = pos;
  const int wl = (int)work.left, wt = (int)work.top;
  const int wr = (int)work.right, wb = (int)work.bottom;
  // 用显式比较而不是 std::min/max：本文件在 NOMINMAX + windows.h 环境下
  //   `(std::max)(...)` 会抑制重载解析（实测 C2672），不如直接写清楚
  if (wr - wl >= iconPx) {
    out.x = (out.x < wl) ? wl : ((out.x > wr - iconPx) ? (wr - iconPx) : out.x);
  } else {
    out.x = wl;
  }
  if (wb - wt >= iconPx) {
    out.y = (out.y < wt) ? wt : ((out.y > wb - iconPx) ? (wb - iconPx) : out.y);
  } else {
    out.y = wt;
  }
  return out;
}

// ---- B4i 切片 4：吸附的**唯一**落点（顺序在夹取之前，见下）----
// 顺序为什么是「先吸附 → 再夹取」而不是反过来：
//   `SnapAnchorToGrid` 内部已经把结果收窄到"仍能完整可见"的**格点**范围内（LayoutEngine 规则②），
//   所以正常情况下夹取是**恒等**的（吸附结果必合法）。保留夹取作为最后一道防线，
//   用于"步长来自回退常量、而工作区比挂件还小"这类退化情形 —— 那时吸附无法保证可见性。
//   若反过来先夹取再吸附，结果会从"合法但非格点"跳到"格点但可能越界"，两条规则互相打架。
POINT SnapThenClamp(POINT want, int iconPx, const RECT& work) {
  mf::GridStep step{};
  // 查询只读、进程内缓存；失败时 step 已填回退值（fromShell=false）
  mf::QueryDesktopIconSpacing(mf::SystemDpi(), &step);
  const POINT snapped = mf::LayoutEngine::SnapAnchorToGrid(want, iconPx, work, step.cx, step.cy);
  return ClampAnchorToWorkArea(snapped, iconPx, work);
}

}  // namespace folder_detail

void FolderWindow::ApplyDpiForWindow() {
  if (!hwnd_) return;
  const UINT dpiBefore = dpi_;
  dpi_ = mf::DpiForWindow(hwnd_);
  // ---- D77g（2026-10-27）：DPI 变了 ⇒ 背板必须作废 ----
  //   σ 是 "DIP × dpi/96" 的**像素半径**，烘焙进像素后就固定了；换屏（125%→150%）
  //   只重排布局不会重裁背板 ⇒ 模糊量还是旧屏的。这里清掉并补抓一次。
  if (dpiBefore != 0 && dpi_ != dpiBefore) {
    {
      std::lock_guard<std::mutex> lk(backdropMu_);
      backdropCur_.reset();
      backdropRect_ = RECT{};
      ++backdropSeq_;
    }
    lastRefreshMs_ = -1.0e9;
    lastShotRequestMs_ = -1.0e9;
  }
  // ---- B4j：DPI 变了 ⇒ 吸附格口必须**重查**（格口物理尺寸随 DPI/屏而变）----
  //   顺序刻意在 InvalidateDesktopGridCache 之后：先失效步长缓存，再查询才会真的打到 Shell。
  //   ⚠ 返回值是 fromShell，尺寸从 outPx 参数拿（与 Create 处同一教训）。
  {
    int pxQueried = 0;
    mf::InvalidateDesktopGridCache();
    collapsedFromShell_ = mf::QueryWidgetIconSizePx(dpi_, &pxQueried, &collapsedFromShell_);
    collapsedPx_ = pxQueried;
  }
  // ---- B4k：块（图形尺寸）同步重查（注册表缓存键含 dpi）----
  {
    int pxQueried = 0;
    blockFromRegistry_ = mf::QueryDesktopIconGraphicSizePx(dpi_, &pxQueried, &blockFromRegistry_);
    blockPx_ = pxQueried;
  }
  int px = collapsedPx_;   // 中间过渡尺寸用格口（Relayout 会按包围盒精调）

  // ---- B4i：DPI 变了 ⇒ ① 步长缓存必须失效（查询结果按 dpi 归一，换屏后不成立）；
  //                     ② 锚点要按新步长重新吸附（否则在新 DPI 下落在"旧格点"上）。
  //   为什么必须 Invalidate：DesktopGrid 的缓存键**含 dpi**，本可自洽；但显式失效更直白，
  //   且覆盖"用户改了桌面图标间距但 dpi 未变"这一情形（那种情况只能靠下次查询）。
  mf::InvalidateDesktopGridCache();
  if (hasLastPos_) {
    const RECT wk = mf::WorkAreaForPoint(lastPos_);
    lastPos_ = fixedMode_ ? ClampAnchorToWorkArea(lastPos_, px, wk)
                          : SnapThenClamp(lastPos_, px, wk);
  }

  RECT r = rect();
  selfMoving_ = true;   // DPI 变化引起的移动不是"用户放置"，不能写进锚点
  SetWindowPos(hwnd_, nullptr, r.left, r.top, px, px, SWP_NOZORDER | SWP_NOACTIVATE);
  selfMoving_ = false;
  // ⚠ 这里**不能**只调 BuildHitTable()：DPI 一变，锚点尺寸/工作区/面板尺寸全变，
  //   而 BuildHitTable() 只按**旧 layout_** 重填矩形 ⇒ 命中表与新 DPI 不一致
  //   （实测隐患：200% DPI 下命中表仍是 100% 的矩形，点哪都不中）。
  //   正确做法是整条重排链路 RelayoutAndRedraw()，它内部会重新 Compute 再 BuildHitTable。
  RelayoutAndRedraw();
}

// ---- B4i：吸附的可观测入口（仅供探针；实现与产品路径完全一致，见头文件注释）----
#ifdef MF_WITH_PROBES
POINT FolderWindow::SnapForTest(POINT want) const {
  // B4j：与产品路径同一口径 —— 真实格口边长（不是回退常量）
  const int iconPx = CollapsedPx();
  const RECT work = mf::WorkAreaForPoint(want);
  mf::GridStep step{};
  mf::QueryDesktopIconSpacing(mf::SystemDpi(), &step);
  const POINT snapped = mf::LayoutEngine::SnapAnchorToGrid(want, iconPx, work, step.cx, step.cy);
  return ClampAnchorToWorkArea(snapped, iconPx, work);
}


void FolderWindow::GridStepForTest(int* cx, int* cy, bool* fromShell) const {
  mf::GridStep step{};
  const bool ok = mf::QueryDesktopIconSpacing(mf::SystemDpi(), &step);
  if (cx) *cx = step.cx;
  if (cy) *cy = step.cy;
  if (fromShell) *fromShell = ok;
}
#endif

// ---- D32：面板格边长（px，方形）—— 与产品**同一条**取值路径（TileStepPx），见头文件 KI-102 注释 ----
#ifdef MF_WITH_PROBES
void FolderWindow::TileStepForTest(int* px) const {
  if (px) *px = TileStepPx();   // 0 = 未采用（引擎走回退），不是"格边长为 0"
}
#endif

// ---- KI-229（2026-10-27）：装一张合成背板（探针用，见头文件说明）----
#ifdef MF_WITH_PROBES
void FolderWindow::SeedBackdropForTest() {
  RECT r = layout_.panel;
  if (!hwnd_ || r.right <= r.left || r.bottom <= r.top) return;
  InflateRect(&r, DipToPx(200, dpi_), DipToPx(200, dpi_));
  const int w = r.right - r.left;
  const int h = r.bottom - r.top;
  if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return;
  auto buf = std::make_shared<std::vector<uint8_t>>((size_t)w * (size_t)h * 4, (uint8_t)0);
  // 中灰不透明：既要让 `hasBg` 成立（GlassShader 读到像素才会走"有背板"分支），
  //   又要让明度自适应（暗抬亮/亮压暗）落在中间档，避免顺带改变观感判据。
  for (size_t i = 0; i + 3 < buf->size(); i += 4) {
    (*buf)[i + 0] = 0x80;
    (*buf)[i + 1] = 0x80;
    (*buf)[i + 2] = 0x80;
    (*buf)[i + 3] = 0xFF;
  }
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    backdropCur_ = std::move(buf);
    backdropRect_ = r;
    backdropW_ = w;
    backdropH_ = h;
    ++backdropSeq_;
  }
  // ⚠ 这两行是夹具的**必要条件**，别删：
  //   `MaybePrewarmBackdrop()` 的 `geomChanged` 只有在 `prewarmPanelRect_` 有效时才可能为真，
  //   而它只在"真的发过一次预热请求"后才被赋值。产品里拖动前必然预热过（日志有 321×321 请求），
  //   探针里没有（不注入抓帧服务 / 桌面快照线程也不发）。
  //   ⇒ 不补这两行，`geomChanged` 在探针里恒为 0，本用例会变成"永远绿"的假断言
  //     （实测：不加时把旧判据放回去也照样绿）。
  prewarmPanelRect_ = layout_.panel;   // 假装"刚预热完，面板就在此处"
  prewarmTried_ = true;
  backdropDrops_ = 0;
  backdropMissFrames_ = 0;
  hadBackdropLastFrame_ = false;
  Log::Info(L"KI-229 探针：装入合成背板 " + std::to_wstring(w) + L"x" + std::to_wstring(h));
}
#endif

void FolderWindow::SavePosition(FolderConfig* folder) const {
  if (!folder) return;
  POINT pos{};
  bool have = false;
  if (hasLastPos_) {
    pos = lastPos_;
    have = true;
  } else if (hwnd_) {
    RECT r = rect();
    if (r.left != 0 || r.top != 0) {
      pos = POINT{r.left, r.top};
      have = true;
    }
  }
  if (!have) return;

  folder->lastMonitor = mf::MonitorDeviceName(hwnd_ ? hwnd_ : GetDesktopWindow());
  bool found = false;
  for (auto& [mon, p] : folder->positions) {
    if (mon == folder->lastMonitor) {
      p = Position{pos.x, pos.y};
      found = true;
      break;
    }
  }
  if (!found) {
    folder->positions.emplace_back(folder->lastMonitor, Position{pos.x, pos.y});
  }
}

void FolderWindow::RestorePosition(const FolderConfig& folder) {
  if (!hwnd_) return;
  auto it = folder.positions.end();
  for (auto i = folder.positions.begin(); i != folder.positions.end(); ++i) {
    if (i->first == folder.lastMonitor) { it = i; break; }
  }
  if (it == folder.positions.end() && !folder.positions.empty()) {
    it = folder.positions.begin();
  }
  if (it == folder.positions.end()) return;

  // B4j：吸附步长按真实格口边长（与 Create/拖动同一口径）
  const int px = CollapsedPx();
  POINT want{it->second.x, it->second.y};
  const RECT work = mf::WorkAreaForPoint(want);
  // 与拖动/Create 共用同一个夹取函数（"屏幕边界概念"只有一处实现）
  // B4i（决策 D-d）：**载入时吸附一次**（固定模式保留用户精确位置，不吸附小图标格点）。
  const POINT c = fixedMode_ ? ClampAnchorToWorkArea(want, px, work)
                             : SnapThenClamp(want, px, work);
  // 只设位置并**同步锚点**：否则 RelayoutAndRedraw 仍按旧锚点布局（窗口会被搬回去）
  lastPos_ = c;
  hasLastPos_ = true;
  SetWindowPos(hwnd_, nullptr, c.x, c.y, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
  RelayoutAndRedraw();
}

void FolderWindow::MoveTo(int x, int y) {
  if (!hwnd_) return;
  // 2026-11-01：复用 `RestorePosition` 那条"屏幕边界概念"的**唯一实现**（SnapThenClamp），
  //   不再在调用方另算一遍夹取 —— 两处各算一遍必然分叉（KI-102 同族）。
  const int px = CollapsedPx();
  const RECT work = mf::WorkAreaForPoint(POINT{x, y});
  const POINT c = fixedMode_ ? ClampAnchorToWorkArea(POINT{x, y}, px, work)
                             : SnapThenClamp(POINT{x, y}, px, work);
  lastPos_ = c;
  hasLastPos_ = true;
  SetWindowPos(hwnd_, nullptr, c.x, c.y, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
  if (fixedMode_) RelayoutAndRedraw();
}

}  // namespace mf
