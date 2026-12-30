#pragma once
// MacFolder · ui/LayoutEngine.h
// B4 切片 1：几何 / 分页 / DPI / 边缘避让（F15）。
//
// 契约唯一真源：
//   · [UI-v3 §6] 面板与包围盒公式、空态口径、锚点与翻转
//   · [设计-v4 §3「边缘避让 / clamp」] 完整避让矩阵（四边 / 任务栏工作区 / 两展开方向 /
//     翻转后与图标不重叠 / 多屏边界），以及 [设计-v4 §7.7]（DIP 计算、间距、格子、分页）
//
// 设计约束（刻意的）：
//   · **纯计算，不碰窗口/GPU**：给定「锚点矩形 + 工作区 + DPI + 网格 + 方向」就能算出全部矩形，
//     于是边缘避让矩阵可以被 `--test-layout` 逐条断言（可判定、可在无显示器环境复现）。
//   · 一切以 **DIP** 表达契约，落屏时才乘 `dpi/96`；物理像素只出现在结果里。
//     这样"3×3 = 324×336"这条契约与 DPI 无关（验收 3 与验收 4 因此可以分开断言）。

#include <windows.h>

#include <string>

namespace mf {

struct GridSpec {
  int cols = 3;
  int rows = 3;
};

inline constexpr int kMinGridCols = 2;
inline constexpr int kMaxGridCols = 8;
inline constexpr int kMinGridRows = 1;
inline constexpr int kMaxGridRows = 6;
inline constexpr int kMaxCellsPerPage = kMaxGridCols * kMaxGridRows;  // 48

// 网格合法性校验、规范化与格式化（产品与配置共用唯一真源）：
//   合法范围：cols ∈ [2, 8]，rows ∈ [1, 6]（单页最多 48 格）。
bool IsValidGrid(GridSpec g);
std::wstring FormatGridText(GridSpec g);
bool TryParseGridText(const std::wstring& text, GridSpec* out);
std::wstring NormalizeGridText(const std::wstring& text, bool allowEmpty);

// 设置里的网格容量文本（预设 "3x3"/"4x4"/"5x4" 或自定义 "CxR"）→ GridSpec。
//   非法值返回 fallback 并记日志 —— 不静默当 3×3（否则"设置没生效"无从追查）。
GridSpec GridFromText(const std::wstring& text, GridSpec fallback = GridSpec{});

struct RectD {   // DIP
  double l = 0, t = 0, r = 0, b = 0;
  double W() const { return r - l; }
  double H() const { return b - t; }
};

struct LayoutInput {
  GridSpec grid{};
  int itemCount = 0;      // 条目总数（决定空态与页数）
  int currentPage = 0;    // 0 基
  RECT anchor{};          // 物理像素：**吸附格口**矩形（B4j：格口 min(cx,cy) 见方）
  // ---- B4k（D23）：收起态块 = 桌面图标**图形**尺寸（比格口小），块下带标签 ----
  //   graphicPx：块边长（物理像素）。0 = 未提供 → 块 == anchor（旧行为，探针/老调用兼容）。
  //   label：收起态标签文案；空 = 无标签（收起包围盒 = 块，与旧契约一致）。
  //   collapsed：**状态提示**。true 时 out.icon = 块、out.widget = 块 ∪ 标签；
  //     false（展开/纯计算）时 out.icon = anchor、out.widget = 面板（见下）。
  //     （B4k 第一轮实测教训：重算若无条件执行，展开态包围盒被缩成块∪标签，
  //       --test-widget 展开态 11 条断言当场报红。）
  int graphicPx = 0;
  const wchar_t* label = nullptr;
  bool collapsed = false;
  RECT workArea{};        // 物理像素：**所属显示器的工作区**（含任务栏扣减）
  UINT dpi = 96;
  // ---- D32（2026-10-15 用户确认方案 A）：面板内部格距 = **桌面网格步长** ----
  //   真源 = DesktopGrid（LVM_GETITEMSPACING，B4i 已在查）；单位**物理像素**（与 anchor 同口径）。
  //   0 = 未提供 → 逐值回退旧契约（kTileDip 92 + kGapDip 8），保证：
  //     · 所有既有断言（不传格步的调用）行为**一字不变**；
  //     · 查询失败 / 桌面格比块还窄的退化路径不改行为。
  //   ⚠ 只影响"面板内部的格距与面板尺寸"，**不动**收起态块在锚点格内的居中口径
  //     （本机 anchor 格口本来就 = min(格步) = 95px，与格步同值，故收起态逐像素不变）。
  //   为什么在引擎里加字段、而不是在调用方换算成尺寸：格距/尺寸/图标格内偏移是**同一组**几何，
  //     拆到两处会分叉（B4k 首版就栽在"两处各算一遍"。）
  int tileStepX = 0;      // 桌面格步（px）
  int tileStepY = 0;      // 桌面格步（px）
  // ⚠ 2026-10-15（D29）：**已删除 `ExpandDir dir`**。
  //   面板不再"朝某一侧展开"，而是**以块的中心为中心**对称张开（用户口径：
  //   "像手机打开软件那样自然的放大过渡，而不是像某一侧展开"）。
  //   随之作废的还有方向翻转（FlipKind）与"避开图标"的推挤（NudgeKind）——
  //   面板按设计**就是**盖住图标原位的，不需要避让。
};

struct LayoutResult {
  bool ok = false;

  // 契约量（DIP）——与 DPI 无关，供验收 3 断言
  RectD panelDip{};
  RectD widgetDip{};
  RectD iconDip{};

  // 落屏量（物理像素）
  RECT panel{};
  RECT widget{};
  RECT icon{};            // 收起态 = **块**（图形尺寸）；anchor 与块不等时仍以块为准
  RECT labelRect{};       // B4k：收起态标签矩形（块下方居中；label 为空时全 0）
  bool hasLabel = false;  // B4k：本次布局是否带标签

  // ---- 2026-10-15：窗口生长动画需要**同时**知道两个端点 ----
  // 此前只有 widget 一个字段，而它在收起态被覆写成"块∪标签"、展开态是"锚点格∪面板"
  //   ⇒ 动画无法同时拿到起点与终点。这里固定记录**收起态包围盒**（任何状态下都有效），
  //   于是 AnimatedWidgetRect() 可以无条件用 [collapsedWidgetRect → widget] 做插值。
  // ⚠ 语义边界：`widget` 仍是"当前状态的包围盒"（既有断言与持久化依赖它，不改）；
  //   `collapsedWidgetRect` 只是**额外**一条信息，不改变任何既有行为。
  RECT collapsedWidgetRect{};
  // 同上：收起态的**块**矩形与**标签**矩形，也**无条件**保留一份。
  //   为什么需要：展开态下 `icon` 是锚点格（120px）、`labelRect` 为空，
  //   而形变起点要画的是"块（60px）+ 标签" ⇒ 必须另存一份收起态几何。
  //   实测证据：只按 icon 取起点时，形变起点帧出现 120×120 方块，
  //   不透明像素 8637 vs 收起态 3957（探针强断言抓出）。
  RECT collapsedIconRect{};
  RECT collapsedLabelRect{};

  // ---- D32：本次布局用的**面板内边距**（px，物理像素；**方形口径下两轴同值**）----
  //   为什么必须报出来：`cells[]` 的排布起点 = panel.left + cellMarginPx（**不是** 16 DIP）。
  //   夹具要断言"格距 == 格边长"就需要这个起点；若夹具自己重推一遍公式，
  //   那条断言就是同义反复（照 KI-102 教训：判定表的输入必须是**被测量**，不能是被测代码的同款算式）。
  //   ⚠ 两个字段都保留（方形口径下值恒相等）：探针同时断言"上下留白 == 左右留白"这条**方形不变量**，
  //     若只留一个字段，那条断言就退化成"自己等于自己"。
  int cellMarginPx = 0;    // 左右留白
  int cellMarginYPx = 0;   // 上下留白（方形口径下 == cellMarginPx）
  // ---- v9：格内**图标偏移**（px）----
  //   与 cellMarginPx 取同一个值（= 面板边距 M）⇒ "面板边 → 图标" == M。
  //   为什么不能沿用 `(格宽−图形)/2`：那个值（本机 17.5→18px）恒大于可收紧的边距，
  //   两者一旦不等，面板就装不下"偏移 + 图形"（内容溢出 7.5px）。详见 PanelMarginPx 注释。
  //   探针据此断言"面板边 → 图标 == cellMarginPx"（接线级判据）。
  int cellOffsetPx = 0;

  GridSpec gridUsed{};     // 可见列数和行数。单页折叠尾部空行，空态 2×1。
  bool empty = false;
  // ⚠ 2026-10-15（D29）：`dirRequested` / `flip` / `nudge` / `flipReason` 已**整体删除** ——
  //   面板改为以块中心为中心（对称放大），不再有"朝某一侧展开 / 翻转 / 避开图标"这些概念。
  //   保留 `coversIcon`（恒为 true 的语义已由"面板含图标"取代，见下）与四边 clamp 标记。
  bool clampedL = false, clampedT = false, clampedR = false, clampedB = false;
  bool fullyVisible = false;   // 面板完整落在工作区内（clamp 的判定列）

  int perPage = 0;         // 配置容量，不能用 gridUsed 反推。空态沿用 2×1。
  int pageCount = 0;
  int page = 0;             // 已按 pageCount 收窄
  int itemsOnPage = 0;

  // 当前页格子（物理像素）；最多 8×6 = 48
  RECT cells[kMaxCellsPerPage]{};
  int cellCount = 0;

  // 分页圆点（仅 pageCount > 1 时有意义）
  bool dotsVisible = false;
  double dotRadiusDip = 0.0;
  int dotCount = 0;
  POINT dotCenters[20]{};   // 物理像素
};

class LayoutEngine {
 public:
  // ---- 契约公式（UI-v3 §6；**D32 之前**的 DAU 口径 = 固定格距）----
  //   ⚠ D32 起，产品路径改为"面板尺寸由**桌面格步**推导"（PanelWidthPx/PanelHeightPx）；
  //     这两个 DIP 函数**保留**为回退契约（未提供格步时逐值不变），既有断言继续用它们。
  static int PanelWidthDip(int cols) { return cols * 92 + (cols - 1) * 8 + 2 * 16; }
  static int PanelHeightDip(int rows) { return 16 + rows * 92 + (rows - 1) * 8 + 10 + 18; }

  // ---- D32（2026-10-15 用户确认「方案 A」→ 同日改**方形口径**）：面板 = 2M + 列数×S ----
  //
  // ⚠ **方形口径（用户 2026-10-15：「让大框和小框一样是正方形的」/「保持方形」；
  //    形状仍是**圆角矩形**，圆角半径不变）**：
  //    展开后的**面板（大框）**与收起态的**块（小框）**都要是正方形 —— 圆角照样是圆角。
  //    格子当然也是正方形（S×S）。**为什么必须二选一**：桌面格步 `95×128` **本身不是方形**
  //    （纵向那 33px 是**名称行**的空间）：
  //      · S = min = 95（**本实现**）：**横向逐像素对齐桌面列**；纵向间距比桌面行紧（行不再对齐）。
  //      · S = max = 128：纵向对齐，但横向比桌面列宽 —— 3 列 384px > 桌面 3 格 285px。
  //    取 min 沿用 `DesktopGrid::QueryWidgetIconSizePx` 的既有口径（挂件是正方块，
  //    "取 min 保证不越过任何一格的边界"）。
  //    ⚠ 块（小框）本来就方：边长 = `QueryWidgetIconGraphicSizePx`（单一 px 值）；本函数只负责大框也方。
  //
  // 为什么是这个式子（每一环都有依据）：
  //   ① **M = max(16 DIP, ⌈(S − 图形)/2⌉)**：前者是原内边距（UI-v3 §6 的 `2×16`，不能缩，
  //      否则玻璃留白消失）；后者是"图形在格内居中"所需的最小留白（少了它图形会被面板边裁掉）。
  //   ② **高度上不再单独加圆点带**：方形口径下"上下留白 == 左右留白"是不变量，
  //      额外来一条 18 DIP 会把格子带顶上去（圆点仍画在面板底部，面板高度足够容下）。
  //   ③ 行/列之间**没有** gap：节距必须逐像素等于 S，多一个 gap 就不是方格了。
  //
  // 实测（本机 120dpi，桌面格步 95×128，图形 60px，16 DIP = 20px）：
  //   S = min(95,128) = 95；M = max(20, ⌈(95−60)/2⌉) = max(20,18) = 20
  //   ⇒ 面板 = 2×20 + 3×95 = **325 × 325 px**（= 260×260 DIP，**正方形**）；条目格 **95×95**（方形）
  //   未提供格步时逐值回退 **324×336 DIP**（旧契约；既有断言与失败路径靠它）。
  static int PanelWidthPx(int cols, int tileStep, int graphicPx, UINT dpi, int* outMarginPx = nullptr);
  static int PanelHeightPx(int rows, int tileStep, int graphicPx, UINT dpi, int* outMarginPx = nullptr);

  // 图形（块）在某一步长内的**居中偏移**（px）。
  //   与既有 `(anchorPx − graphicPx)/2` 同一数学，只是把参考宽度从"格口"换成"格步"；
  //   步长非法 / 比图形还窄 → 返回 -1（调用方应改用锚点格口径，即旧的 (anchor−graphic)/2）。
  //   ⚠ 单独抽出来是为了让 **LayoutEngine 与 Renderer 用同一个函数**：
  //     形变期"图标飞向网格位"的落点与静止态图标位置必须逐像素一致，两处各写一遍必然分叉
  //     （KI-102 同族教训：不许在第二处重新推导同一几何）。
  static int StepOffsetPx(int stepPx, int graphicPx);

  static constexpr int kEmptyCols = 2;      // 空态宽按 2 格
  static constexpr int kEmptyRows = 1;      // 空态高按 1 行
  static constexpr int kIconDip = 96;
  static constexpr int kTileDip = 92;
  static constexpr int kGapDip = 8;
  static constexpr int kPadDip = 8;         // 无格步时的回退内边距（DIP）
  // ---- D33（2026-10-16 用户定稿）：「不要内部文件大小与桌面网格对齐了，只要求图标大小一致」----
  //
  // 用户放弃"面板格距 == 桌面网格步长"（D32 的核心），只保留**图标尺寸与桌面图标一致**（60px，B4k/D24）。
  // 为什么这条改动解开了之前的死结（如实记录，别再绕）：
  //   · D32 下 S 被桌面格步钉死在 95px ⇒ 对称要求 M = ⌈(S−图形)/2⌉ = 18px ⇒ 面板 2×18+3×95 = 321px，
  //     **想更紧凑就只能让图标偏出格心**（上一版那样）⇒ 左右留白不等（实测 20 vs 40px）。
  //   · 抛掉"对齐桌面网格"后 **S 变成自由排版量** ⇒ M 随 S 一起变小 ⇒
  //     **紧凑**与**对称**同时满足，不必再取舍。
  //
  // 现在生效的口径：
  //   格子边长 S = kTileStepDip（本项，DIP→px 取整）    ← 唯一的排版自由度（"图标之间的净距" = S − 图形）
  //   面板内边距 M = max(kPadMinDip, ⌈(S − 图形)/2⌉)    ← 与格内居中偏移恒等 ⇒ 四边留白严格相等
  //   面板 = 2M + n×S（方形网格框）；格子 = S×S；图形（图标）尺寸**不变**
  // 本机实测（120dpi，图形 60px）：
  //   S=85 ⇒ M=⌈25/2⌉=13px ⇒ 面板 281×281，图标净距 25px，边→图标 26px
  //   S=80 ⇒ M=10px ⇒ 面板 260×260，净距 20px，边→图标 20px（更紧，圆角处开始显挤）
  // 换算：本常量按 **DIP** 声明，落屏时 ×dpi/96 取整。要让 120dpi 下正好 85px：
  //   85 × 96 / 120 = 68 DIP（68 × 1.25 = 85.0 ✓）⇒ 取 68。
  static constexpr int kTileStepDip = 68;   // 格边长 S（排版量）⇒ 120dpi 下 = 85px
  static constexpr int kPadMinDip = 8;      // 面板内边距硬下限（≈0.293R 的保守取整；防切圆角）
  // ---- D36（2026-10-16 用户：「优化缩放过程中出现的不等距问题」）----
  //   面板边距 M 的**取值依据**从"图形（图标）"改为"**内容块**（图标 + 间隙 + 一行名称）"。
  //   为什么必须改（实测）：S=85、图标 60 时，格内真实内容高 = 60 + 5 + 18 = **83px**，
  //     几乎占满格高。若 M 仍按 `⌈(S − 图标)/2⌉ = 13` 推，则
  //       · 首行图标顶距面板顶 = M + 格内偏移 = 13 + 1 = 14
  //       · 末行名称底距面板底 = M + (S − 内容块高 − 格内偏移) = 13 + 1 = 14
  //     看似相等，但那个"格内偏移 1px"是内容**溢出格底后**被 Formula 掩盖的假象；
  //     真正的不变量应是"**内容包络到面板边 == M**"。
  //   ⇒ M = max(kPadMinDip, ⌈(S − 内容块高)/2⌉)，与 Renderer::ExpandedIconOffsetY 同源：
  //       M 与"格内居中偏移"再次成为**同一个值**（v9 立下的规矩），只是参考量换成了内容块。
  //   ⚠ 面板公式的**形状不变**（仍是 `2M + n×S`，仍是正方形）——只换 M 的依据，故不构成契约变更。
  //   本机实测（120dpi）：S=85、内容块 83 ⇒ 需要 1px，被下限抬到 8 DIP = 10px
  //     ⇒ 面板 = 2×10 + 3×85 = 275px（原 281），四边留白严格相等。
  static constexpr int kContentNameGapDip = 4;   // 图标底 → 名称顶（与 Renderer 绘制处同值）
  static constexpr int kContentNameLineDip = 14; // 一行名称行高（与 Renderer::kNameLineDip 同值）

  // ---- D36：格内"内容块高"的**唯一实现**（px）----
  //   内容块高 = 图标 + 图标→名称间隙 + 一行名称行高。
  //   ⚠⚠ 为什么必须放在这里、且 Renderer 必须**调它**（我自己实测出来的教训）：
  //     最初 Renderer 用 float 算式（`48*scale + 4*scale + 14*scale`）、
  //     LayoutEngine 用整数算式（`g + ScaleDip(4) + ScaleDip(14)`）。两者在 120dpi 下
  //     分别是 **82.5** 与 **83** —— 差 0.5px。本机 S=85 时被 `kPadMinDip` 下限吞掉了，
  //     但对抗性输入（S=105/115/125/135 @120dpi）下它会**让 M 差 1px**（实测）。
  //     ⇒ 两处各推一遍必然分叉（KI-102 同族）。现在只有这一个实现。
  //   参数 graphicPx = 图形（块）边长 px —— 与调用方用于布局的是同一个量。
  static int ContentBlockHeightPx(int graphicPx, UINT dpi) {
    return graphicPx + ScaleDip(kContentNameGapDip, dpi) + ScaleDip(kContentNameLineDip, dpi);
  }
  static constexpr double kActiveDotScale = 1.15;
  static constexpr int kDotsSizeDip = 6;
  static constexpr int kDotsGapDip = 8;

  // ---- B4k（D23）收起态标签几何（对齐 Windows 桌面图标标签观感）----
  static constexpr int kLabelGapDip = 4;      // 块底到标签顶
  static constexpr int kLabelHeightDip = 16;  // 单行标签带高（字号 12 + 余量）
  static constexpr int kLabelMaxWDip = 96;    // 标签最宽（超出按字符截断，与渲染器一致）
  static constexpr int kLabelFontDip = 12;    // 标签字号（Renderer 同步，改一处必须两处）

  // ---- B4k/D24（2026-10-15 用户实测修正）：块在格口内的纵向留白 ----
  // 与真实桌面图标同位（实测证据见 LayoutEngine.cpp 内的引用注释）：
  //   实测 .lnk 图标在其格内为「水平居中 + 上留白 7 物理px @120dpi」。
  //   7px @120dpi = 5.6 DIP ⇒ 取 6 DIP（落屏 = 7.5px@120，与实测 7px 同量级）。
  //   ⚠ 水平留白**不是常量**：= (格口 − 块)/2，由 Compute 现算（格口随 DPI/用户设置变）。
  static constexpr int kCollapsedTopPadDip = 6;

  // DIP → 物理像素（四舍五入；dpi=96 时恒等）
  static int ScaleDip(int dip, UINT dpi) {
    return (int)((dip * (double)dpi / 96.0) + (((dip * (double)dpi / 96.0) >= 0) ? 0.5 : -0.5));
  }

  // ---- B4i（v7 新增 · 验收 A25）：桌面网格吸附 ----
  //
  // 语义（设计-v6 §3「拖动落点」+ §7.7）：
  //   拖动中**自由跟手**；**松手时**把锚点吸附到最近的桌面格点；吸附后图标仍须**完整可见**。
  //
  // 三条刻意的设计：
  //   ① **纯函数**：不查桌面、不碰窗口 —— 步长由调用方传进来（来自 DesktopGrid）。
  //      这样"吸附数学"能被 `--test-layout` 无窗口逐条断言（与 LayoutEngine 既有风格一致）。
  //   ② **先吸附、再收窄到"仍能完整可见"的格点范围**（规则②）——而不是"先吸附再看要不要 clamp"。
  //      后者会破坏对齐（clamp 到非格点位置），与前一条规则自相矛盾。
  //   ③ **不修改** `ClampAnchorToWorkArea` 的既有语义：它仍是最后一道防线（见 FolderWindow）。
  //
  // 规则（逐条可断言，B4i-计划 §S3）：
  //   ① `snap(v) = origin + round((v - origin) / step) * step`，`origin = work.left/top`
  //   ② 允许的格点范围 = 使 `[x, x+iconPx) ⊂ work` 的那些格点；结果再收窄进此范围
  //   ③ `step <= 0` → 原样返回（调用方已回退常量）；`work` 比 `iconPx` 还小 → 返回 work 左上角
  //
  // 参数：pos = 目标锚点（物理像素，图标左上角）；iconPx = 图标边长（px）；
  //       work = 工作区（物理像素）；stepX/stepY = 格步长（px，来自 DesktopGrid）。
  static POINT SnapAnchorToGrid(POINT pos, int iconPx, const RECT& work, int stepX, int stepY);

  static LayoutResult Compute(const LayoutInput& in);

  // ---- 2026-10-28（KI-231①）：屏幕上一点落在**当前页的第几个格子**（纯几何）----
  //   为什么需要它：`FolderWindow::HitTestPart` 在生长/收缩动画期**刻意**只认 Panel
  //   （KI-194：动画期命中区 = 当前窗口矩形，避免"点到窗口外的格子"），
  //   于是动画期点条目什么都不会发生。要让那一击有意义，必须能按**终态面板几何**
  //   判断"用户点的是哪一格" —— 就是本函数（只读 `layout.cells[]`，不看动画状态）。
  //   · `ptScreen`：屏幕坐标（与 `layout.cells` 同坐标系，调用方负责 ClientToScreen）
  //   · `itemCount`：本页实际条目数（> itemsOnPage 时按 itemsOnPage 截断）
  //   返回 -1 = 没落在任何条目格上（面板空白 / 面板外）。
  static int CellIndexAtPoint(const LayoutResult& layout, POINT ptScreen, int itemCount);
};

}  // namespace mf
