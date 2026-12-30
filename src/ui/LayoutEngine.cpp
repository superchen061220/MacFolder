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

#include "common/Log.h"

namespace mf {

bool IsValidGrid(GridSpec g) {
  return g.cols >= kMinGridCols && g.cols <= kMaxGridCols &&
         g.rows >= kMinGridRows && g.rows <= kMaxGridRows;
}

std::wstring FormatGridText(GridSpec g) {
  return std::to_wstring(g.cols) + L"x" + std::to_wstring(g.rows);
}

bool TryParseGridText(const std::wstring& text, GridSpec* out) {
  // 严格格式："<cols>x<rows>"（支持小写 x / 大写 X；单数字且无前导零或多余字符）
  if (text.size() != 3) return false;
  const wchar_t sep = text[1];
  if (sep != L'x' && sep != L'X') return false;
  if (text[0] < L'0' || text[0] > L'9' || text[2] < L'0' || text[2] > L'9') return false;
  const GridSpec g{(int)(text[0] - L'0'), (int)(text[2] - L'0')};
  if (!IsValidGrid(g)) return false;
  if (out) *out = g;
  return true;
}

std::wstring NormalizeGridText(const std::wstring& text, bool allowEmpty) {
  if (text.empty()) return allowEmpty ? L"" : L"3x3";
  GridSpec g{};
  if (TryParseGridText(text, &g)) return FormatGridText(g);
  return allowEmpty ? L"" : L"3x3";
}

GridSpec GridFromText(const std::wstring& text, GridSpec fallback) {
  GridSpec parsed{};
  if (TryParseGridText(text, &parsed)) return parsed;
  if (!text.empty()) {
    Log::Warn(L"LayoutEngine: 网格容量 \"" + text + L"\" 非法 → 回落 " +
              std::to_wstring(fallback.cols) + L"x" + std::to_wstring(fallback.rows));
  }
  return fallback;
}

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

// ---- D32：图形在某步长内的居中偏移（px）----
// ---- 图形（块）在某一步长内的居中偏移（px）----
//   ⚠ v9 起**面板内不再用它**：为了让"面板边 → 图标"真正收紧，面板的边距 M 与
//     格内偏移必须取**同一个值**（见 LayoutEngine.cpp 的 PanelMarginPx 注释），
//     而 M 可以小于"居中"所需的 ⌈(S−图形)/2⌉ ⇒ 图标在格内偏外。
//     本函数保留给**收起态**（块在吸附格口内居中，B4k/D24 的既有语义未变）。
int LayoutEngine::StepOffsetPx(int stepPx, int graphicPx) {
  if (stepPx <= 0 || graphicPx <= 0) return -1;
  const int off = (stepPx - graphicPx) / 2;
  if (off < 0) return -1;   // 步长比图形还窄：调用方必须退回"锚点格居中"口径
  return off;
}

// ---- D32：面板尺寸（px）= 2×格边距 + 列数×格步（+ 高度上的圆点带）----
// 头文件已写全推导；这里只讲实现上的四个刻意选择：
//   ① **边距分轴**（Mx 管左右、My 管上下），不为"看起来对称"而强行取同一个值。
//      桌面格步本来就不等（本机 95×128：纵向那 33px 是留给名称行的）。若取两轴的最大值当统一边距，
//      左右就会多出 (128−95)/2 ≈ 16px 的空白 —— 那是"为了让公式好看"而制造的偏差，不是桌面几何。
//   ② 门槛比较用**同一 DPI 下的 px**：16 DIP 先换算成 px 再与 ⌈(step−图形)/2⌉ 取大，
//      避免"DIP 比 px"这种跨单位比较（直接比 16 与 18 会得出错误的胜者）。
//   ③ 圆点带 DIP **两侧都留**：面板顶部与底部各让出 18 DIP ⇒ 格子带在面板内**垂直居中**。
//      只留在下方（旧契约的写法）会让格子带整体上移 18 DIP；旧契约能用是因为它本来就
//      "不是按格对齐"的，D32 要求"格子带居中"这条可断言的不变量。
//   ④ 回退路径的**边距口径 = 截断**（不是四舍五入）：旧代码写的是 `Scale(16.0, dpi)`
//      （double 截断），本函数用 ScaleDip 会得到 ±1px 的差异 ⇒ 既有 DPI 断言当场报红。
//      ⇒ 这里显式用 (int) 截断，让"未提供格步"的路径**逐值**等于旧实现。
namespace {
// 面板内边距 M（px）。v9 定稿口径 —— **边距 = 格内居中偏移**，两侧严丝合缝。
//   为什么必须是这个值（我前后试错三次，教训写在这里别再犯）：
//     · 若让"格内偏移"小于"居中值"（曾用 offset=M），图标会**偏向本格左侧** ⇒
//       最左列贴住面板边（20px），而最右列额外多出 `居中−偏移 = 7.5px` 的余量（35~40px）
//       ⇒ **左窄右宽**（用户截图实测：左 20px / 右 40px）。这就是"内部图标距左右边框不相等"。
//     · 正解：**格内偏移 == 居中值 == 边距**。此时首列图标左缘 = 面板左缘 + M，
//       末列图标右缘 = 面板右缘 − M ⇒ 四边留白严格相等；且中间列**正好对准面板中心**
//       （因为 3 列等距、整体居中）。
//   ⇒ M = max(kPadMinDip, ⌈(S−图形)/2⌉)。kPadDip 不再是边距来源（只作无格步时的回退值）。
//
// ---- D36（2026-10-16 用户：「优化缩放过程中出现的不等距问题」）----
//   ⚠⚠ 上面那条 v9 口径**在展开态是错的**，因为它只把**图标**当成格内的内容：
//     展开态的格子里是"图标 + 间隙 + **一行名称**"，实测内容块高 = 60 + 5 + 18 = 83px（S=85）
//     —— 几乎占满格高。只按图标推 M 会让"内容包络"到面板边的距离**两轴不等**
//     （实测终态帧：上 25 / 下 21，左右也差 4px）。
//   ⇒ 参考量从"图形"换成"**内容块**"：M = max(kPadMinDip, ⌈(S − 内容块高)/2⌉)。
//     于是"格内居中偏移 == M"这条 v9 立下的规矩**继续成立**（换的只是参考量），
//     四边留白随之严格相等。面板公式的**形状不变**（仍是 `2M + n×S`）⇒ 非契约变更。
//   ⚠ 内容块高**只有一处实现**（`LayoutEngine::ContentBlockHeightPx`），Renderer 也调它。
//     最初我在 Renderer 另用 float 算式重推了一遍，实测在 120dpi 下与这里差 **0.5px**
//     （82.5 vs 83）—— 本机被 kPadMinDip 下限吞掉，但对抗性输入（S=105…135 @120dpi）
//     下会让 M 差 1px。这就是"两处各推一遍必然分叉"（KI-102 同族）的又一次实例。
int PanelMarginPx(int step, int graphicPx, UINT dpi) {
  const int g = (graphicPx > 0) ? graphicPx : LayoutEngine::ScaleDip(LayoutEngine::kIconDip / 2, dpi);
  const int padPxTrunc = (int)((double)LayoutEngine::kPadDip * (double)dpi / 96.0);  // 无格步时的回退
  if (step <= 0) return padPxTrunc;
  const int contentH = LayoutEngine::ContentBlockHeightPx(g, dpi);   // D36（唯一实现）
  const int ref = (contentH < step) ? contentH : step;   // 内容比格还高时按格算（不产生负边距）
  const int need = (step - ref + 1) / 2;   // ⌈(step − 内容块)/2⌉：格内居中偏移 == 理想边距
  int m = need;
  const int minPadPx = LayoutEngine::ScaleDip(LayoutEngine::kPadMinDip, dpi);
  if (m < minPadPx) m = minPadPx;        // 防切圆角的下限（见头文件推导）
  return m;
}
}  // namespace

int LayoutEngine::PanelWidthPx(int cols, int tileStep, int graphicPx, UINT dpi, int* outMarginPx) {
  const int m = PanelMarginPx(tileStep, graphicPx, dpi);
  if (outMarginPx) *outMarginPx = m;
  if (tileStep > 0) return 2 * m + cols * tileStep;
  // 回退：旧契约（逐值不变）—— 2×16 + cols×92 + (cols−1)×8
  return ScaleDip(PanelWidthDip(cols), dpi);
}

int LayoutEngine::PanelHeightPx(int rows, int tileStep, int graphicPx, UINT dpi, int* outMarginPx) {
  const int m = PanelMarginPx(tileStep, graphicPx, dpi);
  if (outMarginPx) *outMarginPx = m;
  if (tileStep > 0) return 2 * m + rows * tileStep;
  // 回退：旧契约 —— 16 + rows×92 + (rows−1)×8 + 10 + 18
  return ScaleDip(PanelHeightDip(rows), dpi);
}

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
    // 水平留白 = 「块在其**格**内居中」。参考格宽取 `min(锚点格口, 桌面格步)`：
    //   · 本机二者同值（格口 = min(步长) = 95px；见 DesktopGrid::QueryWidgetIconSizePx）
    //     ⇒ 逐像素等于改动前，收起态观感不变；
    //   · 探针/异常机器上二者不等时，取较小者才不会让块越出它实际占的那一格
    //     （实测：探针注入格口 120 而桌面格 95 时，按格口居中会算成 +30，而真实桌面图标是 +17）。
    int refPx = anchorPx;
    if (in.tileStepX > 0 && in.tileStepX < refPx) refPx = in.tileStepX;
    const int padX = (refPx - in.graphicPx) / 2;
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
    // ⚠ D56（KI-176 清零 warning）：`Scale()` 返回 double，**隐式**赋给 `const int` 报 C4244
    //   （"可能丢失数据"）。这里用**显式转换**消警告 —— 语义与改动前**逐值相同**（截断）。
    //   ⚠ 刻意**不**改成 `(int)(Scale(...) + 0.5)`：那会改几何（个别 DPI 下标签高 1px），
    //     属"顺手改产品行为"，超出本项范围；要不要统一成四舍五入口径是独立议题（需自己的证据）。
    const int labelW = (int)Scale((double)kLabelMaxWDip, in.dpi);
    const int labelH = (int)Scale((double)kLabelHeightDip, in.dpi);
    const int cx = (cBlock.left + cBlock.right) / 2;   // ← 块的实际中心（恒定）
    const int lx = cx - labelW / 2;                     // ← 不夹：保证文字与块永远对准
    const int ly = cBlock.bottom + (int)(Scale((double)kLabelGapDip, in.dpi) + 0.5);
    cLabel = RECT{lx, ly, lx + labelW, ly + labelH};
  }
  out.collapsedIconRect = cBlock;
  out.collapsedLabelRect = cLabel;
  // ---- D39（2026-10-16 用户选定「B」）：收起态包围盒做成**正方形** ----
  //   为什么（数学根治，不是修饰）：`FolderWindow::GrowRect` 用**单一等比因子**插值
  //     （`w = w1·s, h = h1·s`），这条式子在两端**宽高比相同**时天然端点保真；
  //     而原来两端是「收起 120x85（非方）↔ 展开 275x275（方）」⇒ 等比**永远到不了**收起端，
  //     `p=0` 只给到 85x85 ⇒ 收起末段"停住 + 硬跳 34px"（用户上报 D38）。
  //   ⇒ 把收起态也做成**正方形**（边长 = **桌面格口** anchor 边长），两端同比 ⇒ 等比插值自动闭合，
  //     **不再需要"末端补形变"**（D38 的补丁可以撤掉）。
  //   ⚠⚠ 边长取 **格口（anchor 边长）**，不是 `kTileStepDip`：
  //     · `kTileStepDip`（68 DIP = 85px）是**面板内部**的格边长（D33 排版量），
  //       它与桌面网格已经**解耦**（D33 明确"不再跟桌面格步走"）—— 用它当挂件在桌面上的占位是错的；
  //     · 用户选 B 的语义是"挂件恰好占**桌面一格**"，量就是**锚点格口**（B4k/D24 的既有语义）；
  //     · 实测：真机格口 95px、探针注入 96 DIP→95px；面板内部格是 85px。两者不是一回事。
  //   ⚠ 为什么不取"包围盒原来的宽 120"：那会让挂件纵向超出格口，吸附时盖住相邻格。
  //   ⚠ 代价（如实登记）：标签最宽 96 DIP = 120px，而正方形只有 95px 宽 ⇒
  //     若沿用"标签矩形固定 120px 宽"，标签会**左右各被裁 12.5px**（窗口是硬边界）。
  //     ⇒ 因此把标签宽度**一并收进包围盒**，由渲染器现有的**末尾省略号**（D25）负责截断。
  {
    const int sq = anchorPx;   // 正方形边长 = 锚点格口（挂件恰好占桌面一格）
    // 块在正方形内**水平居中 + 内容垂直居中**
    const int contentH = (cHasLabel ? (cLabel.bottom - cBlock.top) : (cBlock.bottom - cBlock.top));
    const int sqX = in.anchor.left;                    // 与锚点格口对齐（吸附语义）
    const int sqY = cBlock.top + (contentH - sq) / 2;  // 内容在正方形内垂直居中
    RECT sqRect{sqX, sqY, sqX + sq, sqY + sq};
    // 宽度不足时把标签收进包围盒（否则会被窗口裁掉；截断交给渲染器的省略号）
    if (cHasLabel) {
      cLabel.left = sqRect.left;
      cLabel.right = sqRect.right;
      out.collapsedLabelRect = cLabel;
    }
    out.collapsedIconRect = cBlock;
    out.collapsedWidgetRect = ToRect(RectD{(double)sqRect.left, (double)sqRect.top,
                                           (double)sqRect.right, (double)sqRect.bottom});
  }
  if (cHasLabel) {
    // 状态相关的展开态标签矩形也同步（收起态才用，语义与上方一致）
    out.labelRect = cLabel;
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
  if (cols <= 0 || rows <= 0 || cols > kMaxCellsPerPage / rows) {
    out.ok = false;
    return out;   // 非法网格：调用方应回落到 3×3（不猜）
  }
  // REV-22：分页与拖入用配置容量，几何只收掉单页末尾的空行。
  out.perPage = cols * rows;
  if (!out.empty && in.itemCount <= out.perPage)
    rows = 1 + (in.itemCount - 1) / cols;
  out.gridUsed = GridSpec{cols, rows};

  // ---- 面板尺寸（D33：格边长 = **publishing 排版量 kTileStepDip**，不再跟桌面网格走）----
  //   ⚠ D33（2026-10-16 用户）：「不要内部文件大小与桌面网格对齐了，只要求图标大小一致」。
  //     因此这里**不再读** in.tileStepX/Y（保留字段只为兼容旧调用与"格步可用性"的历史语义）。
  //     图标尺寸仍由 in.graphicPx 决定（= 桌面图标图形尺寸，B4k/D24 既有契约不变）。
  //   ⚠ 空态（2×1 格）同口径，否则空态与有内容态会有两套格距。
  const int tileStepSq = ScaleDip(kTileStepDip, in.dpi);   // px（本机 120dpi ⇒ 85）
  int cellMarginPx = ScaleDip(kPadDip, in.dpi);
  int cellMarginYPx = cellMarginPx;
  // ⚠ KI-188 施工笔记（2026-10-18，KI-187 排查时**误判**过的一段，留痕以免再来一次）：
  //   当时看到"格子带 = 3×85 + 2×10 = 275 = 面板宽，但探针里格子从 110 起"就以为
  //   "面板尺寸与格距用了不同的 S"。**这是误读**：cells[0].left = panel.left + M = 100 + 10，
  //   步长 85 ⇒ cells[2] 右缘 = 265 = 面板右缘 − 10，完全自洽（实测 16:53 的判定表已证实）。
  //   真正导致"面板空白点"失败的，是**夹具选点**落进了首列格（见 ProbeWidget 同名注释）。
  //   ⇒ 面板尺寸公式的入参保持不变：S = tileStepSq（排版量），M 由它推导。
  const double pw = (double)PanelWidthPx(cols, tileStepSq, in.graphicPx, in.dpi, &cellMarginPx);
  const double ph = (double)PanelHeightPx(rows, tileStepSq, in.graphicPx, in.dpi, &cellMarginYPx);
  out.cellMarginPx = cellMarginPx;
  out.cellMarginYPx = cellMarginYPx;
  // 格内图标偏移 == 面板边距 == ⌈(S−图形)/2⌉（**居中值**）。
  //   ⚠ 必须等于居中值：小于它 ⇒ 图标偏向本格左侧 ⇒ 最左列贴边、最右列余量多出
  //     ⇒ 左右留白不等（用户截图实测 左 20 / 右 40）。三者相等时四边留白严格相等，
  //     且中间列正好对准面板中心（用户指正的正确解法）。
  out.cellOffsetPx = cellMarginPx;

  // ---- ① 候选矩形：**以"块"的中心为中心**（2026-10-15 · D29 · 用户口径）----
  // 用户原话：「要的是像手机打开软件那样自然的放大过渡，而不是像某一侧展开，
  //           之前的展开逻辑可以废弃了」。
  // ⇒ 面板不再放在图标的"下方 / 右侧"，而是**以图标为中心四边对称张开**：
  //   这就是手机"点图标 → App 放大铺开"的形态（缩放原点 = 图标中心，无位移）。
  //
  // 原点取**收起态"块"矩形的中心**（`out.collapsedIconRect`），不是锚点格中心：
  //   块在格口内是"水平居中 + 上留白 kCollapsedTopPadDip"，块中心比格口中心高约 22px；
  //   用户点的是**看得见的块**，缩放原点必须与它一致，否则放大时会看到内容整体下移。
  //
  // 随之作废：方向选择、上下翻转、左右对齐、以及"避开图标所在格"的推挤 ——
  //   面板按设计**就是**盖住图标原位的（对称放大的必然结果），不需要避让。
  const double ocx = (out.collapsedIconRect.left + out.collapsedIconRect.right) / 2.0;
  const double ocy = (out.collapsedIconRect.top + out.collapsedIconRect.bottom) / 2.0;
  double pl = ocx - pw / 2.0;
  double pt = ocy - ph / 2.0;

  // ---- ② 四边 / 工作区 clamp（含任务栏：workArea 已是工作区）----
  // 先右/下再左/上：面板比工作区还大时，「左上优先」不会被后一轮抵消。
  // ⚠ 贴边时 clamp 会让"中心"偏离图标（即用户已确认接受的 B′ 退化形态：
  //   左下角的挂件会表现为"从角落向外长大"）。
  if (pl + pw > (double)in.workArea.right) { pl -= (pl + pw) - (double)in.workArea.right; out.clampedR = true; }
  if (pt + ph > (double)in.workArea.bottom) { pt -= (pt + ph) - (double)in.workArea.bottom; out.clampedB = true; }
  if (pl < (double)in.workArea.left) { pl = (double)in.workArea.left; out.clampedL = true; }
  if (pt < (double)in.workArea.top) { pt = (double)in.workArea.top; out.clampedT = true; }

  RectD panel{pl, pt, pl + pw, pt + ph};

  out.panelDip = RectD{panel.l / (double)in.dpi * 96.0, panel.t / (double)in.dpi * 96.0,
                       panel.r / (double)in.dpi * 96.0, panel.b / (double)in.dpi * 96.0};
  out.panel = ToRect(panel);
  out.fullyVisible = (out.panel.left >= in.workArea.left) && (out.panel.top >= in.workArea.top) &&
                     (out.panel.right <= in.workArea.right) && (out.panel.bottom <= in.workArea.bottom);

  // ---- 包围盒：展开 = 「图标格 ∪ 面板」----
  // 对称放大下面板**总是**含住图标格（面板以块中心为中心、且远大于块），
  //   故并集恒等于面板矩形本身 —— 这里仍写并集，是为了对"面板小于格口"的极端网格保持稳健。
  {
    RectD iconRect{(double)in.anchor.left, (double)in.anchor.top,
                   (double)in.anchor.right, (double)in.anchor.bottom};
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

  // 多页共用完整几何，末页不会改变面板高度。
  out.pageCount = out.empty ? 0 : 1 + (in.itemCount - 1) / out.perPage;
  out.page = 0;
  if (out.pageCount > 0) out.page = std::clamp(in.currentPage, 0, out.pageCount - 1);
  out.itemsOnPage = (out.pageCount == 0) ? 0
                                         : std::min(out.perPage, in.itemCount - out.page * out.perPage);

  // ---- 格子排布（D32 方形口径：节距与格子边长 = 同一个 S；回退时 = 旧的 tile+gap / tile）----
  //   两种口径共用同一段代码，只有"步距"与"格子边长"两个量不同：
  //     · 有格步：S = min(stepX, stepY)（**方形**，见上），格子 = S×S（一格一个条目）
  //     · 回退   ：tile+g（92 DIP + 8 gap），格子边长 = tile（旧行为，逐值不变）
  //   起点一律 = panel + M（回退时 M == 16 DIP 的 px 值，与旧代码一致）。
  const double fallbackPitch = Scale((double)kTileDip, in.dpi) + Scale((double)kGapDip, in.dpi);
  const double fallbackTile = Scale((double)kTileDip, in.dpi);
  const double pitch = (tileStepSq > 0) ? (double)tileStepSq : fallbackPitch;
  const double cellSide = (tileStepSq > 0) ? (double)tileStepSq : fallbackTile;
  // 滑到未满的末页时，离场页仍需要完整格位。命中数量只算当前页实际条目。
  out.cellCount = std::min(out.itemsOnPage, kMaxCellsPerPage);
  for (int i = 0; i < cols * rows && i < kMaxCellsPerPage; ++i) {
    int c = i % cols, r = i / cols;
    RECT cell{};
    cell.left = (LONG)std::floor(panel.l + cellMarginPx + c * pitch + 0.5);
    cell.top = (LONG)std::floor(panel.t + cellMarginYPx + r * pitch + 0.5);
    cell.right = cell.left + (LONG)cellSide;
    cell.bottom = cell.top + (LONG)cellSide;
    out.cells[i] = cell;
  }

  // ---- 分页圆点（UI-v8 §5：直径 6 / 间距 8；仅 pageCount>1）----
  //   ⚠ 2026-10-24（B7b-2）：**纵坐标不能沿用 UI-v8 的「底部留白 10 + 圆点区 18」**。
  //     那条公式属于"面板底留 28 DIP"的版式；而本产品 D32 起面板是**正方形**
  //     （2M + rows×S），底部只有 M（≈8–10px）的留白 —— 18px 的圆点带**根本不存在**。
  //     圆点从 v1 起就算好了却**从没被画过**，所以这个几何缺口一直没人发现：
  //     按原公式画，三个圆点会正好压在最后一行格子的下沿上。
  //   ⇒ 改为落在**真实的下留白**里：圆心 = panel.bottom − M/2，半径夹到 (M−1)/2
  //     （既不碰格子也不溢出面板）。M ≥ 7 时仍是规格里的 6px 直径。
  out.dotsVisible = (out.pageCount > 1);
  if (out.dotsVisible) {
    const int shownDots = std::min(out.pageCount, 20);
    const double ds = Scale((double)kDotsSizeDip, in.dpi);
    const double dg = Scale((double)kDotsGapDip, in.dpi);
    const double totalW = shownDots * ds + (shownDots - 1) * dg;
    const double cx0 = (panel.l + panel.r) / 2.0 - totalW / 2.0 + ds / 2.0;
    const double bottomMargin = (double)out.cellMarginYPx;
    const double cy = panel.b - bottomMargin / 2.0;
    // 半径（px）→ 夹到留白内 → 折回 DIP（`dotRadiusDip` 的语义保持"由渲染器乘 scale"）
    double rpx = Scale(kDotsSizeDip / 2.0, in.dpi);
    const double maxRpx = (bottomMargin - 1.0) / (2.0 * kActiveDotScale);
    if (rpx > maxRpx) rpx = (maxRpx > 0.5 ? maxRpx : 0.5);
    out.dotRadiusDip = rpx * 96.0 / (double)(in.dpi ? in.dpi : 96);
    out.dotCount = shownDots;
    for (int i = 0; i < shownDots; ++i) {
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

// ---- 2026-10-28（KI-231①）：屏幕点 → 格子号（纯几何；见头文件说明）----
int LayoutEngine::CellIndexAtPoint(const LayoutResult& layout, POINT ptScreen, int itemCount) {
  int n = itemCount;
  if (n > layout.itemsOnPage) n = layout.itemsOnPage;
  if (n > layout.cellCount) n = layout.cellCount;
  if (n <= 0) return -1;
  for (int i = 0; i < n; ++i) {
    const RECT& c = layout.cells[i];
    if (c.right <= c.left || c.bottom <= c.top) continue;   // 空槽（未填满的最后一页）
    if (ptScreen.x >= c.left && ptScreen.x < c.right && ptScreen.y >= c.top &&
        ptScreen.y < c.bottom) {
      return i;
    }
  }
  return -1;
}

}  // namespace mf
