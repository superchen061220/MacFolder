#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include "ui/LayoutEngine.h"
#include "ui/DesktopGrid.h"
#include "ui/Material.h"

namespace mf {
using namespace folder_detail;

// ---- B4j：收起态**格口**边长（px）。缓存缺失时当场查询（Create 前的极端路径兜底）----
//   查询本身带缓存，反复调用无额外开销；失败时回退 96 DIP（QueryWidgetIconSizePx 已处理）。
//   ⚠ 返回值 = fromShell；尺寸从 outPx 参数拿（与 Create 处同一教训）。
int FolderWindow::CollapsedPx() const {
  if (collapsedPx_ > 0) return collapsedPx_;
  int px = 0;
  collapsedFromShell_ = mf::QueryWidgetIconSizePx(dpi_, &px, &collapsedFromShell_);
  collapsedPx_ = px;
  return px;
}

// ---- B4k：收起态**块**（图形）边长（px）。同上，惰性查询。
int FolderWindow::BlockPx() const {
  if (blockPx_ > 0) return blockPx_;
  int px = 0;
  blockFromRegistry_ = mf::QueryDesktopIconGraphicSizePx(dpi_, &px, &blockFromRegistry_);
  blockPx_ = px;
  return px;
}

// ---- B7b-4a（2026-10-28）：外投影的边距与窗口矩形 ----
//   语义："窗口矩形 = 内容包围盒 + 2×margin"。margin = 0 时退化为旧契约（逐值不变）。
//   为什么把"膨胀"抽成一个函数：窗口矩形有**四处**写入点（重排、动画帧、提交资源、
//   渲染输入），其中任何一处忘了加 margin，都会出现"投影被裁掉一半"或"位图比窗口大"。
int FolderWindow::ShadowMarginPx() const { return mf::DipToPx(shadowMarginDip_, dpi_); }

RECT FolderWindow::InflateByShadow(RECT r) const {
  const int m = ShadowMarginPx();
  if (m > 0) InflateRect(&r, m, m);
  return r;
}

// ---- KI-290：动画期固定画布 = 两端矩形的并集（见头文件说明）----
//   ⚠ 必须是**并集**而不是"终点"：`GrowRectF` 连**中心**一起插值，内容会横向/纵向划过屏幕；
//     只取一端会把另一端的中间帧裁掉（收起时尤其明显：t=0 的内容是整块面板）。
//   ⚠ 本函数是"画布"的唯一真源：TickAnimation / RelayoutAndRedraw / UpdateLayeredContent
//     三处都必须问它，各自算一份必然分叉（KI-102 家族）。
RECT FolderWindow::AnimCanvas() const {
  if (!anim_.running()) return RECT{};
  const AnimKind k = anim_.kind();
  if (k != AnimKind::Expand && k != AnimKind::Collapse && k != AnimKind::Resize) return RECT{};
  RECT from{}, to{};
  WidgetEndpoints(&from, &to);
  if (from.right <= from.left || from.bottom <= from.top) return RECT{};
  if (to.right <= to.left || to.bottom <= to.top) return RECT{};
  RECT u{};
  u.left = (std::min)(from.left, to.left);
  u.top = (std::min)(from.top, to.top);
  u.right = (std::max)(from.right, to.right);
  u.bottom = (std::max)(from.bottom, to.bottom);
  return u;
}

void FolderWindow::SetShadowMarginDip(int dip) {
  const int v = (dip > 0) ? dip : 0;   // 负值无意义（内缩不是这套机制）
  if (v == shadowMarginDip_) return;
  shadowMarginDip_ = v;
  Log::Info(L"B7b-4a: 外投影边距 → " + std::to_wstring(v) + L" DIP（" +
            std::to_wstring(ShadowMarginPx()) + L" px）");
  RelayoutAndRedraw();
}


// ---- D32：面板格边长（px，**方形**）----
//   与吸附共用**同一个** DesktopGrid 查询（同一份进程内缓存 ⇒ 不增加跨进程调用）。
//   只读、带超时、失败不重试 —— 全部约束沿用 DesktopGrid 的契约，这里不再重复实现。
//   返回 0 = "未采用格步"（引擎据此走旧契约回退），**不是**"格边长为 0"。
//   ⚠ 为什么取 **min(stepX, stepY)**（用户 2026-10-15「让大框和小框一样是正方形的」）：
//     · 桌面格步非方形（本机 95×128，纵向那 33px 是名称行空间）；要方形必须二选一。
//     · 取 min ⇒ **横向仍逐像素对齐桌面列**；取 max 则横向比桌面列宽（3 列 384px > 桌面 3 格 285px）。
//     · 与 `QueryWidgetIconSizePx` 的既有口径一致（挂件是正方块，取 min 保证不越过任何一格的边界）。
int FolderWindow::TileStepPx() const {
  mf::GridStep step{};
  const bool ok = mf::QueryDesktopIconSpacing(dpi_, &step);
  if (!ok || step.cx <= 0 || step.cy <= 0) return 0;   // 失败/非法 ⇒ 0（不静默当成"很小的格"）
  return (step.cx < step.cy) ? step.cx : step.cy;
}

void FolderWindow::RelayoutAndRedraw(bool skipContentIfUnchanged) {
  if (!hwnd_) return;
  dpi_ = mf::DpiForWindow(hwnd_);

  // ---- 布局（B4 切片 1 的 LayoutEngine：纯计算，含边缘避让）----
  RECT w = rect();   // 仅用于诊断日志里的"窗口当前矩形"
  LayoutInput in;
  in.grid = grid_;
  in.itemCount = (int)items_.size();
  in.currentPage = currentPage_;
  // 锚点取**窗口左上角的持续记录**（lastPos_），不要用 rect() 反推：
  //   向下展开时二者恰好重合，但面板一旦被 clamp/翻到上方（设计 §3 规则③），
  //   窗口左上就不再是图标块位置 —— 那时用 rect() 会把图标块也算错，命中表全歪。
  //   （曾有一个 MakeAnchor() 辅助函数走这条路，算完立即被下面三行覆盖 —— 那是死代码，
  //     已删除：留着会让读者以为锚点是从 rect() 推出来的。）
  const POINT anchorPos = hasLastPos_ ? lastPos_ : POINT{w.left, w.top};
  // B4j：锚点矩形 = 吸附**格口**边长（B4k 起格口只做吸附基准，不再是可见块尺寸）。
  //   ⚠ 展开面板的尺寸公式（UI-v3 §6）完全不动 —— 用户确认"面板不变"。
  //     面板与图标之间的 gap/翻转判据仍以 LayoutEngine 内的 DIP 常量为准；
  //     锚点变大只影响"面板从哪里开始长"，避让/翻转逻辑自动适配。
  const int iconPx = CollapsedPx();
  in.anchor = RECT{anchorPos.x, anchorPos.y, anchorPos.x + iconPx, anchorPos.y + iconPx};
  // B4k：块 = 图形尺寸 + 标签文案（LayoutEngine 据此算收起态块矩形/标签/包围盒）；
  //   collapsed 状态必须传给引擎（第一轮实测教训：不传会让展开态包围盒被缩成块∪标签）。
  in.graphicPx = BlockPx();
  in.label = label_.c_str();
  in.collapsed = !expanded_;
  in.workArea = mf::WorkAreaForPoint(anchorPos);
  in.dpi = dpi_;
  // ---- D32：面板格边长 = 桌面格步的**方形口径**（px）；失败/非法 ⇒ 保持 0 ⇒ 引擎回退旧契约 ----
  //   ⚠ 这里刻意**不做**"失败就用 96/取整"之类的补救：回退到旧契约至少自洽（面板仍是个规整矩形），
  //     而拿一个来路不明的数去"对齐"只是自欺（观感仍是"对不上"）。
  //   ⚠ 方形口径下两轴同值 ⇒ tileStepX / tileStepY 都填同一个数（引擎另有 min 兜底，两处一致）。
  {
    const int s = TileStepPx();
    if (s > 0) {
      in.tileStepX = s;
      in.tileStepY = s;
    }
  }

  LayoutResult lay = LayoutEngine::Compute(in);
  if (!lay.ok) {
    Log::Error(L"FolderWindow: LayoutEngine 返回无效布局，保持原状不重绘");
    return;
  }
  layout_ = lay;
  currentPage_ = lay.page;

  // ---- 窗口尺寸 = 包围盒 ----
  // ⚠ LayoutEngine **只算展开态**（LayoutInput 里没有 collapsed 字段，这是刻意分工）：
  //   `layout_.widget` 永远是"图标 ∪ 面板"的展开包围盒。收起态必须由本类自己决定 ——
  //   首版偷懒直接用 layout_.widget，实测探针当场抓出两个假象：① Create() 时条目还没喂进来
  //   （items_ 为空 → 走空态分支 → 窗口建成 280×300 而非 96×96）；② 收起时窗口不回缩。
  int bw = 0;
  int bh = 0;
  if (expanded_) {
    bw = lay.widget.right - lay.widget.left;
    bh = lay.widget.bottom - lay.widget.top;
    if (bw <= 0 || bh <= 0) {
      Log::Error(L"FolderWindow: 展开包围盒非正，拒绝改尺寸 " + std::to_wstring(bw) + L"x" +
                 std::to_wstring(bh));
      return;
    }
  } else {
    // 收起态：窗口 == LayoutEngine 的收起包围盒（块 ∪ 标签，B4k 覆盖式重算已写入 lay.widget）。
    //   无标签时它恰等于块矩形（与旧"窗口==图标块"行为一致）。
    bw = lay.widget.right - lay.widget.left;
    bh = lay.widget.bottom - lay.widget.top;
    if (bw <= 0 || bh <= 0) {
      bw = bh = BlockPx();
      layout_.widget = lay.icon;
      Log::Warn(L"FolderWindow: 收起包围盒异常，回退块尺寸 " + std::to_wstring(bw) + L"px");
    }
  }
  {
    // 诊断日志：DPI / 窗口 / 锚点 / **工作区** / 目标包围盒 / 翻转 一起打 ——
    //   缺了 workArea 这一项，上一轮排查"拖到底部不翻转"时只能靠推断（现在一眼可见）。
    //
    // ---- 2026-10-31：**拖动中不打这条**（拖动卡顿的主因之一）----
    //   `Log::Write` 每条都 fflush，而这条 420 字符。拖动时 WM_MOUSEMOVE 每像素一条 ⇒
    //   每帧一次同步磁盘刷写：实测把 1:1 跟手的窗口拖动压成一跳一跳。
    //   拖动期间的几何变化已由"超过阈值 / 松手吸附"两条日志（各一次）覆盖，排障信息不丢。
    if (!skipContentIfUnchanged) {
      wchar_t d[420]{};
      _snwprintf_s(d, _TRUNCATE,
                   L"FolderWindow: relayout dpi=%u work=(%d,%d)-(%d,%d) win=(%d,%d)-(%d,%d) anchor=(%d,%d)-(%d,%d) 目标包围盒=%dx%d expanded=%d items=%d panel=(%d,%d)-(%d,%d) clamp(LTRB)=%d%d%d%d",
                   dpi_, in.workArea.left, in.workArea.top, in.workArea.right, in.workArea.bottom,
                   w.left, w.top, w.right, w.bottom,
                   in.anchor.left, in.anchor.top, in.anchor.right, in.anchor.bottom,
                   bw, bh, expanded_ ? 1 : 0, (int)items_.size(),
                   lay.panel.left, lay.panel.top, lay.panel.right, lay.panel.bottom,
                   lay.clampedL ? 1 : 0, lay.clampedT ? 1 : 0, lay.clampedR ? 1 : 0, lay.clampedB ? 1 : 0);
      mf::Log::Info(d);
    }
  }
  // 位置用**并集包围盒**（不是锚点）—— 理由见上。
  // ⚠⚠ 必须用**成员 `layout_.widget`**，不能用局部 `lay.widget`：收起态刚把 `layout_.widget`
  //    覆盖成图标矩形，而 `lay.widget` 仍是展开包围盒 ⇒ 收起态窗口会被放到**面板**的位置
  //    （实测日志实证：win=(1515,…) 而 anchor=(1800,…)，差 285px；用户看到"图标在 A、窗口在 B"，
  //    拖动时视觉上图标不动、像是"卡死"）。
  // ⚠ 并且必须**屏蔽 WM_WINDOWPOSCHANGED 对锚点的覆写**：引擎自己重排会移动窗口，
  //   若那次移动被当成"用户放置"，锚点会被带偏（向上翻转时偏整整"面板高+间隙"）。
  //   实测证据：修复窗口原点后，DragBy 的位移基准被污染 430px（= panelH 420 + gap 10）。
  // ⚠ 2026-10-15（修"收回 bug"）：**动画进行中，窗口矩形必须由动画插值决定**，
  //   不能用"当前状态"的包围盒 —— 收起时 `expanded_` 已 false ⇒ `layout_.widget`
  //   就是收起包围盒 ⇒ 窗口会在**第一帧直接缩到最小**，动画只剩内容在淡变（观感很跳）。
  //   这里与 TickAnimation 走**同一个函数** AnimatedWidgetRect()，两端一致。
  RECT winRect{layout_.widget.left, layout_.widget.top, layout_.widget.left + bw,
               layout_.widget.top + bh};
  if (anim_.running() && anim_.kind() == AnimKind::Resize) {
    resizeToRect_ = (layout_.panel.right > layout_.panel.left &&
                     layout_.panel.bottom > layout_.panel.top)
                        ? layout_.panel
                        : layout_.widget;
    if (resizeFromRect_.left == resizeToRect_.left &&
        resizeFromRect_.top == resizeToRect_.top &&
        resizeFromRect_.right == resizeToRect_.right &&
        resizeFromRect_.bottom == resizeToRect_.bottom) {
      anim_.Stop();
    }
  }
  if (anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse ||
       anim_.kind() == AnimKind::Resize)) {
    // ---- KI-290：动画期窗口 = 固定画布（两端并集）----
    //   与 TickAnimation 走**同一个函数**（AnimCanvas），两端一致；这里负责"Start 那一帧就把
    //   画布铺开"，之后整段动画 TickAnimation 的幂等守卫不会再有动作。
    const RECT c = AnimCanvas();
    if (c.right > c.left && c.bottom > c.top) winRect = c;
  }
  const RECT winRectOut = InflateByShadow(winRect);
  const POINT destination{winRectOut.left, winRectOut.top};
  // DComp 另行呈现。拖动若能复用旧位图，也只移动窗口。
  auto moveWindow = [&]() {
    const bool wasMoving = selfMoving_;
    selfMoving_ = true;
    SetWindowPos(hwnd_, nullptr, destination.x, destination.y,
                 winRectOut.right - winRectOut.left, winRectOut.bottom - winRectOut.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    selfMoving_ = wasMoving;
  };
  // 展开态的包围盒**记一份缓存**（收起动画的起点，见头文件说明）
  if (expanded_) expandedWidgetRect_ = layout_.widget;

  BuildHitTable();


  // ---- 2026-10-31（用户：「拖动卡顿、不跟手」）：拖动期**能只移就不画** ----
  //   整条拖动路径原先每次 WM_MOUSEMOVE 都跑一遍"布局 → Renderer（逐像素玻璃 + 文字）
  //   → UpdateLayeredWindow(memcpy 整幅)"。实测这才是跟手性的瓶颈：窗口位置已经变了，
  //   但屏幕上要等这一帧画完才刷新，鼠标与窗口之间就积累出可见的延迟。
  //
  //   关键观察：拖动**不改变内容相对窗口的几何** —— 面板永远以块中心为中心、格子相对面板固定，
  //   所以整幅位图可以原样复用，只需要 SetWindowPos 平移窗口（分层窗移动由 DWM 直接重定位）。
  //   ⇒ 判据 = "窗口尺寸不变 + 面板相对窗口的偏移不变"。
  //
  //   两个必须有的守卫：
  //     · **有背板快照时不能跳过** —— 玻璃要采样"新位置的桌面"，位图不能跟着窗口平移
  //       （D74 起产品无背板，这条是给将来恢复读屏留的正确性边界）；
  //     · 动画进行中不跳过 —— 那一帧的位图是插值几何，尺寸判据本来就会变，显式排除更安全。
  if (skipContentIfUnchanged && !anim_.running()) {
    const int ow = winRectOut.right - winRectOut.left;
    const int oh = winRectOut.bottom - winRectOut.top;
    const int relL = layout_.panel.left - winRect.left;
    const int relT = layout_.panel.top - winRect.top;
    bool hasBackdrop = false;
    {
      std::lock_guard<std::mutex> lk(backdropMu_);
      hasBackdrop = backdropCur_ && !backdropCur_->empty();
    }
    const bool sameSize = drawnValid_ && ow == drawnW_ && oh == drawnH_;
    const bool sameRel = !expanded_ || (relL == drawnRelL_ && relT == drawnRelT_);
    if (sameSize && sameRel && !hasBackdrop) {
      moveWindow();
      RebuildPanelShape();
      ++dragSkipRedrawCount_;   // 观测：这条优化真的走到了（探针据此断言，不靠注释自证）
      return;   // 位图与窗口位移无关 ⇒ 直接复用上一帧，窗口已经在上面移到位了
    }
  }

  if (comp_ && comp_->ready()) moveWindow();
  UpdateLayeredContent(anim_.running() ? anim_.progress() : 1.0, &destination);
  RebuildPanelShape();  // KI-187：提交后才能用新窗口边界计算命中区域。
  MaybePrewarmBackdrop();
}

void FolderWindow::BuildHitTable() {
  // hitTable_[0] = 图标块；[1] = 面板（展开态才有）；其后 = 当前页条目格
  hitTable_.clear();
  hitTable_.push_back(layout_.icon);
  if (expanded_) {
    hitTable_.push_back(layout_.panel);
    for (int i = 0; i < layout_.itemsOnPage && i < layout_.cellCount; ++i) {
      hitTable_.push_back(layout_.cells[i]);
    }
  }
}

bool FolderWindow::IsPointInCellContent(int cell, POINT ptScreen) const {
  if (cell < 0 || cell >= layout_.cellCount || cell >= layout_.itemsOnPage) return false;
  const RECT& cr = layout_.cells[(size_t)cell];
  const int w = cr.right - cr.left;
  const int h = cr.bottom - cr.top;
  if (w <= 0 || h <= 0) return false;
  // 留出图标四周视觉空白缝隙供大窗口拖动，防止满员网格内拖动误触启动条目：
  // 85px 格内左右各让出 ~10px（列间形成 ~20px 拖拽通道，面板左右边距扩至 ~20px），
  // 上下让出 4–5px（面板顶边/行间更宽容），中心图标与名称仍完全可点。
  const int insetX = std::clamp(w / 8, DipToPx(6, dpi_), DipToPx(10, dpi_));
  const int insetTop = std::clamp(h / 16, DipToPx(4, dpi_), DipToPx(6, dpi_));
  const int insetBottom = std::clamp(h / 20, DipToPx(3, dpi_), DipToPx(5, dpi_));
  RECT inner{cr.left + insetX, cr.top + insetTop, cr.right - insetX, cr.bottom - insetBottom};
  if (inner.right <= inner.left || inner.bottom <= inner.top) inner = cr;
  return PtInRect(&inner, ptScreen) != FALSE;
}

// ---- KI-187：展开态的"内部/外部"判据 ----
//
// 用户口径（2026-10-18，两次纠正后定稿）：
//   **「在展开后的内部任何地方点击都不能收起，只有点击外部才会收起。」**
//   ⇒ "内部" = **整个面板矩形**（不是圆角内缩后的形状，也不是窗口残留的留白）；
//      "外部" = 面板矩形之外（含挂件几何之外的一切）。
//
// 为什么必须改（两次都实测复现，不是推断）：
//   ① **原图标位置点一下就收起** —— `HitTestPart` 里 `layout_.icon`（锚点格）的判定
//      **排在面板前面**，而展开态面板以块中心为中心、把锚点整个盖住 ⇒ 点"同一位置"
//      先命中 `IconTile` ⇒ `ToggleExpand()` ⇒ 收起。用户报的正是这一条。
//      修法：**展开态不认 icon**（锚点已被面板覆盖），顺序改为 条目格 → 面板 → 外部。
//   ② 上一版把"圆角外侧"也算外部 ⇒ 面板四角的内部点击会被收起，与"内部任何地方"冲突。
//      修法：**面板形状 = 完整矩形**（不再内缩圆角），见 RebuildPanelShape。
//
// 坐标口径（实测确认）：layout_.panel 是**屏幕坐标**（LayoutEngine 以 anchorPos 为输入，
//   RelayoutAndRedraw 里 anchorPos = 屏幕坐标 lastPos_）。
// 动画期：展开/收起期间画的玻璃 = AnimatedWidgetRect(进度)（按窗口矩形缩放），
//   故"内部"取当前**画出来的**玻璃矩形，而不是终态 panel —— 否则刚展开就整块可点、
//   刚收起却整块算外部，两种都与看到的画面不符。
void FolderWindow::RebuildPanelShape() {
  panelShape_.active = false;
  if (!hwnd_) return;
  RECT pr = GlassRect();
  if (pr.right <= pr.left || pr.bottom <= pr.top) return;   // 面板无效 ⇒ 回落窗口矩形口径
  // 内部 = 面板矩形 ∩ 窗口矩形（面板被工作区 clamp 推开时，窗口内的面板部分才是内部）
  const RECT win = rect();
  const RECT box{(std::max)(pr.left, win.left), (std::max)(pr.top, win.top),
                 (std::min)(pr.right, win.right), (std::min)(pr.bottom, win.bottom)};
  panelShape_.active = true;
  panelShape_.box = box;     // 空矩形（无交集）⇒ 窗口内一律算外部，语义自洽
  // 圆角不再参与命中（用户口径 = 完整矩形内部都算内部）。字段保留只为诊断输出。
  panelShape_.rx = (int)mf::LayoutEngine::ScaleDip(Renderer::kPanelRadiusDip, dpi_);
  panelShape_.k = 0;
}


#ifdef MF_WITH_PROBES
bool FolderWindow::PanelContainsForTest(const RECT& panelInsideWindow, UINT, POINT pt) {
  // 与产品同一个判据：**矩形内即内部**（圆角不参与，见 RebuildPanelShape 的用户口径）。
  return PtInRect(&panelInsideWindow, pt) != FALSE;
}
#endif


FolderWindow::HitPart FolderWindow::HitTestPart(POINT ptScreen, int* cellIndex) const {
  if (cellIndex) *cellIndex = -1;
  if (!hwnd_) return HitPart::None;
  // ---- 2026-10-21：生长/收缩动画期间，命中区 = **当前画出来的窗口矩形** ----
  //   为什么必须单独一条（用户可见的误操作）：窗口逐帧长大，但 `hitTable_` 是**终态**
  //   几何（BuildHitTable 只在重排时建一次），而面板以块中心为中心 ⇒ 终态的中间格
  //   恰好盖住"原来图标那一点"。于是展开动画中再点一下图标，会命中 `cells[4]`
  //   ⇒ 走 BeginInternalDrag/CommitInternalDrag（甚至启动条目），而用户以为自己
  //   只是"又点了一下文件夹"。收起方向同理（窗口还大、块已小，命中会落到块外）。
  //   ⇒ 生长期间只认"当前玻璃"：里面一律算内部（不收起、也不启动任何条目），
  //     外面算外部（展开态 → 收起）。条目/拖动从**动画结束后**才开始，语义最稳。
  if (anim_.running() && (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse ||
                          anim_.kind() == AnimKind::Resize)) {
    RECT g = AnimatedWidgetRect(anim_.progress());
    if (g.right <= g.left || g.bottom <= g.top) g = rect();   // 异常兜底：退回窗口矩形
    return PtInRect(&g, ptScreen) ? HitPart::Panel : HitPart::None;
  }
  // ---- KI-187（2026-10-18，用户两次纠正后定稿）----
  // 用户口径：**展开后的内部任何地方点击都不能收起，只有点击外部才收起。**
  //   "内部" = 整个面板矩形；"外部" = 面板矩形之外。
  //
  // ⚠⚠ 原来这里的第一行是 `if (PtInRect(&layout_.icon, pt)) return HitPart::IconTile;`，
  //   而展开态面板**以块中心为中心**把锚点整个盖住 ⇒ 点"原来图标那个位置"先命中 IconTile
  //   ⇒ WM_LBUTTONUP 走 `ToggleExpand()` ⇒ **点内部却收起**。这正是用户反复报的现象。
  //   ⇒ 展开态**不认 icon**（锚点已被面板覆盖），判定顺序 = 条目格 → 面板 → 外部；
  //     收起态才是 icon 优先（那时面板不存在，点块就是要展开/拖动）。
  if (!expanded_) {
    // ---- KI-234（2026-10-27，用户上报「鼠标交互不灵敏」）：命中区 = **块 ∪ 标签** ----
    //   修前只认 `layout_.icon`（图形块）—— 但收起态窗口矩形是 LayoutEngine 算出的
    //   "块 ∪ 标签"包围盒，标签带（块下方约 30px）**在窗口里却不在命中区** ⇒
    //   点文件夹名字既不展开、也不拖动、也没有任何日志，纯死区。
    //   用户手最自然的落点恰恰是"名字"，所以这条比它的面积更显眼。
    //   改成 `layout_.widget`（= 收起态窗口矩形）后：点名字 = 点图标（同一语义，含右键菜单）。
    //
    // ---- 2026-10-31（用户：「点击后要能立即触发，不要点两次」）：命中区再补上**投影边距** ----
    //   窗口 = 内容包围盒 + 四周 margin（B7b-4a）。分层窗的透明像素**照样收鼠标**，
    //   所以那圈 margin 是"点得到、但没人理"的死区：它在视觉上紧贴图标（10 DIP ≈ 12px），
    //   用户按下的点经常正好落在里面 ⇒ 一次点击被吞，必须再点一次（这就是"不灵敏"的实感）。
    //   ⇒ 收起态命中区 = `layout_.widget` 外扩同一个 margin（= 窗口矩形）。
    //     展开态不受影响（走下面的 Cell / Panel / 外部三分支，语义仍是 KI-187 的"内部不收起"）。
    RECT hit = InflateByShadow(layout_.widget);
    if (PtInRect(&hit, ptScreen)) return HitPart::IconTile;
  }
  POINT gridPoint = ptScreen;
  if (expanded_ && anim_.running() && anim_.kind() == AnimKind::Page) {
    // 只允许点击已滑入的目标页条目，避免误启动旧页同一格对应的新条目。
    if (!PtInRect(&layout_.panel, ptScreen)) return HitPart::None;
    const int stride = layout_.panel.right - layout_.panel.left;
    gridPoint.x += (LONG)std::lround((PagePosition(anim_.progress()) - currentPage_) * stride);
  }
  for (size_t i = 2; i < hitTable_.size(); ++i) {
    if (PtInRect(&hitTable_[i], gridPoint)) {
      if (cellIndex) *cellIndex = (int)i - 2;
      return HitPart::Cell;
    }
  }
  // 面板：**完整矩形**（圆角不参与命中 —— 用户口径"内部任何地方都不收起"）
  if (expanded_) {
    if (panelShape_.active) {
      if (panelShape_.contains(ptScreen)) return HitPart::Panel;
    } else if ((layout_.panel.right - layout_.panel.left) > 0 &&
               PtInRect(&layout_.panel, ptScreen)) {
      // 形状未就绪（理论上只在 hwnd 未建或面板无效时）：回落面板矩形口径，绝不丢"内部"
      return HitPart::Panel;
    }
  }
  return HitPart::None;
}

FolderWindow::MenuKind FolderWindow::MenuKindForPoint(POINT ptScreen, int* cellIndex) const {
  int cell = -1;
  const HitPart part = HitTestPart(ptScreen, &cell);
  if (cellIndex) *cellIndex = cell;
  switch (part) {
    case HitPart::Cell:
      return MenuKind::Item;
    case HitPart::Panel:
      // 展开态的空白/圆角内部：面板级操作
      return MenuKind::Panel;
    case HitPart::IconTile:
      // 收起态图标块：UI-v8 §5 明确「与面板菜单同源」（否则"设置/新建/退出"在收起态没有入口，
      //   A24 的三入口也就少了一个）
      return MenuKind::Panel;
    case HitPart::None:
    default:
      return MenuKind::None;
  }
}

bool FolderWindow::HitTest(POINT ptScreen) const {
  if (!hwnd_) return false;
  RECT r = rect();
  return PtInRect(&r, ptScreen) != FALSE;
}

RECT FolderWindow::rect() const {
  RECT r{};
  if (hwnd_) GetWindowRect(hwnd_, &r);
  return r;
}

void FolderWindow::DragBy(POINT screenDelta) {
  // 探针用：与真实鼠标走**同一条**代码路径（不是另抄一份），否则"程序化测过"证明不了"鼠标能用"。
  if (!hwnd_) return;
  // ⚠ 位移基准必须是**锚点（lastPos_）**，不能用 rect()：
  //   展开态（尤其向上翻转/水平 clamp 后）rect() 是**并集包围盒**，其左上角不是图标位置。
  //   实测证据：窗口改放 widget 原点后，用 rect() 当基准会使 DragBy 少走一个"面板高+间隙"。
  RECT w = rect();
  const POINT base = hasLastPos_ ? lastPos_ : POINT{w.left, w.top};
  // B4j：夹取边界也按真实格口边长（与"完整可见"语义一致）
  const int iconPx = CollapsedPx();
  POINT want{base.x + screenDelta.x, base.y + screenDelta.y};
  const RECT work = mf::WorkAreaForPoint(want);
  lastPos_ = ClampAnchorToWorkArea(want, iconPx, work);
  hasLastPos_ = true;
  RelayoutAndRedraw();
  FollowBackdrop();               // D70：与鼠标拖动同一条跟随逻辑
}

// KI-187 探针诊断：**实际画玻璃**的那个矩形（屏幕坐标，物理像素）。
//   展开/收起动画中 = AnimatedWidgetRect(当前进度)（Renderer 正是按它填圆角的）；
//   静止态 = layout_.panel（与 Renderer 的 containerRect 同源）。
//   "面板外"一词的定义必须与"看到的玻璃"一致，所以夹具取这个值，不自己推。
// ⚠ KI-273（2026-10-30）：本函数**产品路径在用**（RebuildPanelShape 拿它算
//   "内部 = 面板 ∩ 窗口"），不是测试专用 —— 名字里已经去掉 ForTest，
//   清理测试代码时不要删它。
RECT FolderWindow::GlassRect() const {
  if (anim_.running() && (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
    return AnimatedWidgetRect(anim_.progress());
  }
  return layout_.panel;
}

namespace folder_detail {
bool PanelShape::contains(POINT pt) const {
  if (!active) return false;
  // ⚠ KI-187（2026-10-18 用户最终口径）：**内部 = 整个面板矩形**，圆角不参与命中。
  //   下面那段 `k>0` 的圆角判定已失效（产品侧 k 恒为 0），保留代码只为兼容旧调用；
  //   切勿再把它接回去 —— 用户明确否掉了"圆角外算外部"。
  if (k <= 0) {
    return pt.x >= box.left && pt.x < box.right && pt.y >= box.top && pt.y < box.bottom;
  }
  if (pt.x < box.left || pt.x >= box.right || pt.y < box.top || pt.y >= box.bottom) return false;
  // 四个角的圆之外 ⇒ 不在玻璃上（等价于 Renderer 的 RoundedRect 填充）。
  //   中间十字带（离任一边都 ≥ k）恒在矩形内 ⇒ 一定在玻璃上。
  const int l = box.left, t = box.top, r = box.right, b = box.bottom;
  int cx = 0;
  int cy = 0;
  bool corner = true;
  if (pt.x < l + k) {
    cx = l + k;                 // 左角圆心 = 内边界
  } else if (pt.x >= r - k) {
    cx = r - k;
  } else {
    cx = pt.x;
    corner = false;
  }
  if (corner) {
    if (pt.y < t + k) {
      cy = t + k;
    } else if (pt.y >= b - k) {
      cy = b - k;
    } else {
      corner = false;
    }
  } else {
    cy = pt.y;
  }
  if (!corner) return true;
  const int dx = pt.x - cx;
  const int dy = pt.y - cy;
  return dx * dx + dy * dy <= k * k;
}
}  // namespace folder_detail
}  // namespace mf
