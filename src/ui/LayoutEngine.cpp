// MacFolder · ui/LayoutEngine.cpp
// B4 切片 1 实现。契约见 LayoutEngine.h 头部注释（UI-v3 §6 + 设计-v4 §3/§7.7）。
//
// 落地顺序**必须**是：候选矩形 → 方向翻转 → 四边/工作区 clamp → 与图标不重叠（规则④）。
// 设计-v4 §3 明写"翻转后仍需按①②clamp"、"必要时整体偏移 8 DIP"，且①的口径是
// "宁可偏离图标锚点也不越界" —— 所以 **clamp 的优先级高于规则④**：两者冲突时保留 clamp，
// 并如实把残余遮挡记进 `coversIcon`（不假装成功）。

#include "ui/LayoutEngine.h"

#include <algorithm>
#include <cmath>

namespace mf {
namespace {

double Scale(double dip, UINT dpi) { return dip * (double)dpi / 96.0; }

RECT ToRect(const RectD& d) {
  RECT r{};
  r.left = (LONG)std::floor(d.l + 0.5);
  r.top = (LONG)std::floor(d.t + 0.5);
  r.right = (LONG)std::floor(d.r + 0.5);
  r.bottom = (LONG)std::floor(d.b + 0.5);
  return r;
}

bool Intersects(const RectD& a, const RectD& b) {
  return !(a.r <= b.l || b.r <= a.l || a.b <= b.t || b.b <= a.t);
}

}  // namespace

LayoutResult LayoutEngine::Compute(const LayoutInput& in) {
  LayoutResult out;
  out.icon.left = in.anchor.left;
  out.icon.top = in.anchor.top;
  out.icon.right = in.anchor.right;
  out.icon.bottom = in.anchor.bottom;
  out.iconDip.l = 0; out.iconDip.t = 0;
  out.iconDip.r = Scale(0, in.dpi) + (double)kIconDip;
  out.iconDip.b = (double)kIconDip;

  // ---- B4k（D23/D24）：块（图形尺寸）在**格口内居中**，与锚点（格口）分离 ----
  //   仅**收起态**（in.collapsed）生效；展开态/纯计算路径 out.icon = anchor（原语义）。
  //   ⚠ 第一轮实测教训：重算若无条件执行，展开态包围盒被缩成"块 ∪ 标签"，
  //     --test-widget 展开态 11 条断言当场报红 —— 这就是 collapsed 字段存在的理由。
  //
  //   ⚠⚠ 2026-10-15 用户实测修正（D24）：首版把块画在**格口左上角**（左留白 0），
  //     用户当场指出「窗口应该吸附在网格中间而不是右上」。
  //     截屏实测真实桌面图标（.lnk）在其格口内的位置（证据：
  //     docs/evidence/B4k-align/desktop-physical-20261015.png）：
  //       · 图标图形 60×60（与本挂件块同尺寸）；
  //       · **左留白 17px = (95−60)/2 ⇒ 水平居中**；
  //       · 上留白 7px（贴顶，下方留给名称行）。
  //     ⇒ 本实现按同一几何：水平居中、纵向上留白 kCollapsedTopPadDip。
  const int anchorPx = in.anchor.right - in.anchor.left;

  // ---- 收起态几何：**无条件**算一份（与 in.collapsed 无关）----
  // 为什么必须无条件（2026-10-15 实测教训，由探针强断言抓出）：
  //   `out.icon` / `out.labelRect` / `out.hasLabel` 都是**状态相关**输出 ——
  //   展开态下 `out.icon = anchor`（格口，本机 120px），而不是块（60px）、且 hasLabel=false。
  //   窗口生长动画需要**同时**知道"收起态长什么样"（起点）与"展开态长什么样"（终点）；
  //   若只按 out.icon 记一份"收起态包围盒"，展开时拿到的其实是**锚点格**，
  //   ⇒ 形变起点帧画出 120×120 的方块（正确应为 60×60 的块 + 标签）。
  //   证据：定序帧 p=0 的不透明像素 8637 vs 收起态 3957（判据容许 ≤8%）。
  //   ⇒ 现在统一在下面算好 cBlock/cLabel，再按状态赋给 out.*（展开态语义一字不变）。
  RECT cBlock = out.icon;   // 默认 = anchor（无块信息时的旧行为）
  if (in.graphicPx > 0 && in.graphicPx < anchorPx) {
    const int padX = (anchorPx - in.graphicPx) / 2;                    // 水平居中
    // ⚠ D24 实测教训：这里必须**显式四舍五入**。首版写 `const int padY = Scale(...)`，
    //   而文件内的 `Scale()` 返回 double（7.5），赋给 int 时 C++ 执行**截断**得 7，
    //   与库内其它落屏量（ToRect/ScaleDip 都是 floor(x+0.5)）**口径不一致**；
    //   --test-widget 当场报「实测上留白=7 期望=8」抓到这条分叉（该 FAIL 是正确的）。
    const int padY = (int)(Scale((double)kCollapsedTopPadDip, in.dpi) + 0.5);
    cBlock = RECT{in.anchor.left + padX, in.anchor.top + padY,
                  in.anchor.left + padX + in.graphicPx,
                  in.anchor.top + padY + in.graphicPx};
  }

  // ---- B4k：收起态标签矩形（**中心恒定 = 块的实际中心**）----
  //   命中语义（仅显示、不热）由 FolderWindow 负责；这里只产出几何。
  //   ⚠ D24 连带修正：块改为格内居中后，标签中心必须取**块的实际中心**
  //     ((icon.left+icon.right)/2)，不能再用 anchor.left + 块宽/2 ——
  //     后者会让标签相对块向左偏 (格口−块)/2，观感上"名字没对上图标"。
  //
  //   ⚠⚠ 2026-10-15 用户实测修正（D25）：**不要再把标签矩形夹进工作区**。
  //     标签带宽 96 DIP（120px@125%）> 块宽 60px ⇒ `lx = cx − 60` 本来就向左伸 60px；
  //     挂件吸附在**最左一列**时 `lx = anchor.left − 13 < 0`，旧代码把它夹到
  //     `workArea.left = 0` ⇒ 矩形被钉在边界、而文字又在**矩形内居中**绘制
  //     ⇒ 文字整体相对块**右偏 13px**，且越靠左偏得越多（用户截图现象：
  //     "在最左侧会出现这种情况"）。
  //     ⇒ 现在**不夹矩形**：文字中心恒定 = 块中心（用户选定"文字中心固定跟块"）。
  //       靠边时文字可超出屏幕数像素 —— 真实桌面图标在边缘同样如此，行为一致。
  RECT cLabel{};
  const bool cHasLabel = (in.label != nullptr && in.label[0] != L'\0');
  if (cHasLabel) {
    const int labelW = Scale((double)kLabelMaxWDip, in.dpi);
    const int labelH = Scale((double)kLabelHeightDip, in.dpi);
    const int cx = (cBlock.left + cBlock.right) / 2;   // ← 块的实际中心（恒定）
    const int lx = cx - labelW / 2;                     // ← 不夹：保证文字与块永远对准
    const int ly = cBlock.bottom + (int)(Scale((double)kLabelGapDip, in.dpi) + 0.5);
    cLabel = RECT{lx, ly, lx + labelW, ly + labelH};
  }
  out.collapsedIconRect = cBlock;
  out.collapsedLabelRect = cLabel;
  {
    RectD cu{(double)cBlock.left, (double)cBlock.top, (double)cBlock.right, (double)cBlock.bottom};
    if (cHasLabel) {
      cu.l = std::min(cu.l, (double)cLabel.left);
      cu.t = std::min(cu.t, (double)cLabel.top);
      cu.r = std::max(cu.r, (double)cLabel.right);
      cu.b = std::max(cu.b, (double)cLabel.bottom);
    }
    out.collapsedWidgetRect = ToRect(cu);
  }

  // ---- 状态相关输出（展开态语义与改动前**逐值相同**）----
  if (in.collapsed) {
    out.icon = cBlock;
    out.labelRect = cLabel;
    out.hasLabel = cHasLabel;
  }

  // ---- 网格与空态（UI-v3 §6）----
  out.empty = (in.itemCount <= 0);
  int cols = out.empty ? kEmptyCols : in.grid.cols;
  int rows = out.empty ? kEmptyRows : in.grid.rows;
  if (cols <= 0 || rows <= 0 || cols * rows > 20) {
    out.ok = false;
    return out;   // 非法网格：调用方应回落到 3×3（不猜）
  }
  out.gridUsed = GridSpec{cols, rows};
  out.dirRequested = in.dir;

  const double panelWd = PanelWidthDip(cols);
  const double panelHd = PanelHeightDip(rows);
  const double icon = (double)kIconDip;
  const double gap = (double)kAnchorGapDip;

  // ---- ① 候选矩形（未避让）----
  double pl, pt;
  if (in.dir == ExpandDir::Down) {
    pl = (double)in.anchor.left;
    pt = (double)in.anchor.top + Scale(icon + gap, in.dpi);
  } else {
    pl = (double)in.anchor.left + Scale(icon + gap, in.dpi);
    pt = (double)in.anchor.top;
  }

  // ---- ② 方向翻转（UI-v3 §6：下方剩余 < 面板高 + 16 → 向上；右侧不足 → 右对齐）----
  const double pw = Scale(panelWd, in.dpi);
  const double ph = Scale(panelHd, in.dpi);
  if (in.dir == ExpandDir::Down) {
    const double below = (double)in.workArea.bottom - (pt + ph);
    if (below < Scale((double)kFlipGapDip, in.dpi)) {
      pt = (double)in.anchor.top - Scale(gap, in.dpi) - ph;
      out.flip = FlipKind::DownToUp;
      out.flipReason = L"下方剩余空间 < 面板高 + 16";
    }
  } else {
    const double right = (double)in.workArea.right - (pl + pw);
    if (right < Scale((double)kFlipGapDip, in.dpi)) {
      pl = (double)in.anchor.left + Scale(icon, in.dpi) - pw;   // 右对齐
      out.flip = FlipKind::RightAlign;
      out.flipReason = L"右侧剩余空间 < 面板宽 + 16 → 右对齐";
    }
  }

  // ---- ③ 四边 / 工作区 clamp（含任务栏：workArea 已是工作区，规则②）----
  // 先右/下再左/上：面板比工作区还大时，「左上优先」不会被后一轮抵消。
  if (pl + pw > (double)in.workArea.right) { pl -= (pl + pw) - (double)in.workArea.right; out.clampedR = true; }
  if (pt + ph > (double)in.workArea.bottom) { pt -= (pt + ph) - (double)in.workArea.bottom; out.clampedB = true; }
  if (pl < (double)in.workArea.left) { pl = (double)in.workArea.left; out.clampedL = true; }
  if (pt < (double)in.workArea.top) { pt = (double)in.workArea.top; out.clampedT = true; }

  // ---- ④ 与图标不重叠（"必要时整体偏移 8 DIP"）----
  // 远离图标的方向由「实际生长方向」决定（翻转后语义相反），不是由请求方向决定。
  RectD panel{pl, pt, pl + pw, pt + ph};
  RectD iconRect{(double)in.anchor.left, (double)in.anchor.top,
                 (double)in.anchor.right, (double)in.anchor.bottom};
  if (Intersects(panel, iconRect)) {
    const bool horizontal = (in.dir == ExpandDir::Right);
    // 未翻转 → 面板在图标的下/右 → 远离 = +轴；翻转后（上/右对齐）→ 远离 = −轴
    const double sign = (out.flip == FlipKind::None) ? 1.0 : -1.0;
    double moved = 0.0;
    const double step = Scale((double)kNudgeStepDip, in.dpi);
    // 先试整 8 DIP；若仍相交，则继续按 4 DIP 步进（上限 96 DIP），直到不相交或顶到工作区边界。
    double guard = 0.0;
    while (Intersects(panel, iconRect) && guard <= Scale(96.0, in.dpi)) {
      double d = (guard == 0.0) ? step : Scale(4.0, in.dpi);
      if (horizontal) {
        double nl = panel.l + sign * d;
        if (nl < (double)in.workArea.left || (nl + pw) > (double)in.workArea.right) { out.nudge = NudgeKind::BlockedByWorkArea; break; }
        panel.l = nl; panel.r = nl + pw;
      } else {
        double nt = panel.t + sign * d;
        if (nt < (double)in.workArea.top || (nt + ph) > (double)in.workArea.bottom) { out.nudge = NudgeKind::BlockedByWorkArea; break; }
        panel.t = nt; panel.b = nt + ph;
      }
      moved += d;
      guard += d;
    }
    out.nudgeDip = moved / (double)in.dpi * 96.0;
    if (out.nudge != NudgeKind::BlockedByWorkArea) out.nudge = NudgeKind::AwayFromIcon;
  }
  out.coversIcon = Intersects(panel, iconRect);

  out.panelDip = RectD{panel.l / (double)in.dpi * 96.0, panel.t / (double)in.dpi * 96.0,
                       panel.r / (double)in.dpi * 96.0, panel.b / (double)in.dpi * 96.0};
  out.panel = ToRect(panel);
  out.fullyVisible = (out.panel.left >= in.workArea.left) && (out.panel.top >= in.workArea.top) &&
                     (out.panel.right <= in.workArea.right) && (out.panel.bottom <= in.workArea.bottom);

  // ---- 包围盒（UI-v3 §6）：展开 = 锚点格 ∪ 面板 ----
  // 实现一律取「图标格 ∪ 面板」——它在未避让时**恒等于** UI-v3 §6 的公式
  // （向下 3×3：max(324,96)=324 宽 × 96+8+336=440 高），而翻转/避让后仍然正确。
  // 探针里对公式值做等式断言，保证实现没有偏离契约。
  {
    RectD u = iconRect;
    u.l = std::min(u.l, panel.l); u.t = std::min(u.t, panel.t);
    u.r = std::max(u.r, panel.r); u.b = std::max(u.b, panel.b);
    out.widget = ToRect(u);
    out.widgetDip = RectD{0, 0, (u.r - u.l) / (double)in.dpi * 96.0, (u.b - u.t) / (double)in.dpi * 96.0};
  }
  // ---- B4k：收起态包围盒**覆盖式**重算（块 ∪ 标签），仅 in.collapsed 时执行 ----
  //   展开态保持上面的"锚点格 ∪ 面板"（原语义）；收起态窗口只需罩住
  //   "块 + 标签"（这才是用户看得见的全部内容）。块比格口小时若仍按锚点算，
  //   收起窗口会比可见内容多出一圈透明区（无谓扩大命中/遮挡）。
  if (in.collapsed) {
    // 直接用上面**无条件算好**的那一份（同一算式，避免两处各算一遍导致分叉）
    out.widget = out.collapsedWidgetRect;
  }

  // ---- 分页（设计-v4 §7.7：perPage = cols*rows）----
  out.perPage = cols * rows;
  out.pageCount = out.empty ? 0 : (in.itemCount + out.perPage - 1) / out.perPage;
  out.page = 0;
  if (out.pageCount > 0) out.page = std::clamp(in.currentPage, 0, out.pageCount - 1);
  out.itemsOnPage = (out.pageCount == 0) ? 0
                                         : std::min(out.perPage, in.itemCount - out.page * out.perPage);

  const double padX = Scale(16.0, in.dpi);
  const double padT = Scale(16.0, in.dpi);
  const double tile = Scale((double)kTileDip, in.dpi);
  const double g = Scale((double)kGapDip, in.dpi);
  for (int i = 0; i < out.itemsOnPage && i < 20; ++i) {
    int c = i % cols, r = i / cols;
    RECT cell{};
    cell.left = (LONG)std::floor(panel.l + padX + c * (tile + g) + 0.5);
    cell.top = (LONG)std::floor(panel.t + padT + r * (tile + g) + 0.5);
    cell.right = cell.left + (LONG)tile;
    cell.bottom = cell.top + (LONG)tile;
    out.cells[i] = cell;
    out.cellCount = i + 1;
  }

  // ---- 分页圆点（UI-v3 §5：6 DIP / 间距 8 / 区域高 18 / bottom 2；仅页数>1）----
  out.dotsVisible = (out.pageCount > 1);
  if (out.dotsVisible) {
    const double ds = Scale((double)kDotsSizeDip, in.dpi);
    const double dg = Scale((double)kDotsGapDip, in.dpi);
    const double totalW = out.pageCount * ds + (out.pageCount - 1) * dg;
    const double cx0 = (panel.l + panel.r) / 2.0 - totalW / 2.0 + ds / 2.0;
    const double cy = panel.b - Scale((double)kDotsBottomDip, in.dpi) - Scale((double)kDotsBandDip, in.dpi) / 2.0;
    out.dotRadiusDip = kDotsSizeDip / 2.0;
    out.dotCount = out.pageCount;
    for (int i = 0; i < out.pageCount && i < 20; ++i) {
      out.dotCenters[i].x = (LONG)std::floor(cx0 + i * (ds + dg) + 0.5);
      out.dotCenters[i].y = (LONG)std::floor(cy + 0.5);
    }
  }

  out.ok = true;
  return out;
}

// ---- B4i：桌面网格吸附（验收 A25）----
// 头文件已写全语义与三条设计取舍，这里只讲"为什么这样算"：
//
// ① 原点取**工作区左上角**（决策 D-f）。理由：`LVM_GETITEMSPACING` 只给**步长**、不给相位；
//    要拿真实相位必须 `LVM_GETITEMPOSITION`（跨进程写指针）或 `IFolderView` —— 前者破红线。
//    ⇒ 取一个**确定的、可复现的**原点，并把"与桌面已有图标差几像素"如实记进 B4i §R2 风险。
// ② 横向/纵向分别吸附（步长本来就可能不等：实测本机 95×128）。
// ③ 收窄方式：先算出"最近格点"，再把它夹到**合法格点范围**内。合法范围用整数索引表达，
//    避免"先算像素再 clamp 到非格点"破坏对齐（那正是规则②要防的）。
POINT LayoutEngine::SnapAnchorToGrid(POINT pos, int iconPx, const RECT& work, int stepX, int stepY) {
  POINT out = pos;

  // 规则③：步长非法 → 原样返回（调用方已回退常量，不该在这里再猜）
  if (stepX <= 0 || stepY <= 0) return out;

  const int wl = (int)work.left, wt = (int)work.top;
  const int wr = (int)work.right, wb = (int)work.bottom;

  // 规则③：工作区比图标还小 → 无合法位置，返回工作区左上角（"尽量可见"的最后手段）
  const int availW = wr - wl;
  const int availH = wb - wt;
  if (availW < iconPx || availH < iconPx) {
    out.x = wl;
    out.y = wt;
    return out;
  }

  // 规则②：合法格点索引范围。锚点 x 落在 [wl + k*stepX, wl + k*stepX + stepX) 内都吸附到同一点；
  //   要求整块图标完整可见 ⇒ x ∈ [wl, wr - iconPx]。
  //   最大合法索引 = floor((wr - iconPx - wl) / stepX)（≥0，因为 availW ≥ iconPx）。
  const int maxKx = (wr - iconPx - wl) / stepX;
  const int maxKy = (wb - iconPx - wt) / stepY;

  // 最近格点索引（四舍五入到最近整数格；负数索引会在下一步被夹回 0）
  const double kxRaw = ((double)pos.x - wl) / (double)stepX;
  const double kyRaw = ((double)pos.y - wt) / (double)stepY;
  long long kx = (long long)std::floor(kxRaw + 0.5);
  long long ky = (long long)std::floor(kyRaw + 0.5);

  // 夹进合法范围（**先吸附再收窄**，保证"吸附"与"完整可见"同时成立）
  if (kx < 0) kx = 0;
  if (ky < 0) ky = 0;
  if (kx > maxKx) kx = maxKx;
  if (ky > maxKy) ky = maxKy;

  out.x = wl + (int)(kx * stepX);
  out.y = wt + (int)(ky * stepY);
  return out;
}

}  // namespace mf
