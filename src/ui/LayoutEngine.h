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

namespace mf {

enum class ExpandDir { Down, Right };

struct GridSpec {
  int cols = 3;
  int rows = 3;
};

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
  //     false（展开/纯计算）时 out.icon = anchor、out.widget = anchor ∪ 面板（原语义）。
  //     （B4k 第一轮实测教训：重算若无条件执行，展开态包围盒被缩成块∪标签，
  //       --test-widget 展开态 11 条断言当场报红。）
  int graphicPx = 0;
  const wchar_t* label = nullptr;
  bool collapsed = false;
  RECT workArea{};        // 物理像素：**所属显示器的工作区**（含任务栏扣减）
  UINT dpi = 96;
  ExpandDir dir = ExpandDir::Down;
};

// 避让动作的可读记录（进证据，便于"结论可被复核"）
enum class FlipKind { None, DownToUp, RightAlign };
enum class NudgeKind { None, AwayFromIcon, BlockedByWorkArea };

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

  GridSpec gridUsed{};
  bool empty = false;
  ExpandDir dirRequested = ExpandDir::Down;
  FlipKind flip = FlipKind::None;
  NudgeKind nudge = NudgeKind::None;
  double nudgeDip = 0.0;
  const wchar_t* flipReason = L"";
  bool clampedL = false, clampedT = false, clampedR = false, clampedB = false;
  // 规则④：翻转/避让后**面板是否仍覆盖图标所在格**（"必要时整体偏移 8 DIP"）
  bool coversIcon = false;
  bool fullyVisible = false;   // 面板完整落在工作区内（规则①②的判定列）

  int perPage = 0;
  int pageCount = 0;
  int page = 0;             // 已按 pageCount 收窄
  int itemsOnPage = 0;

  // 当前页格子（物理像素）；最多 5×4 = 20
  RECT cells[20]{};
  int cellCount = 0;

  // 分页圆点（仅 pageCount > 1 时有意义）
  bool dotsVisible = false;
  double dotRadiusDip = 0.0;
  int dotCount = 0;
  POINT dotCenters[20]{};   // 物理像素
};

class LayoutEngine {
 public:
  // ---- 契约公式（UI-v3 §6）----
  static int PanelWidthDip(int cols) { return cols * 92 + (cols - 1) * 8 + 2 * 16; }
  static int PanelHeightDip(int rows) { return 16 + rows * 92 + (rows - 1) * 8 + 10 + 18; }
  static constexpr int kEmptyCols = 2;      // 空态宽按 2 格
  static constexpr int kEmptyRows = 1;      // 空态高按 1 行
  static constexpr int kIconDip = 96;
  static constexpr int kTileDip = 92;
  static constexpr int kGapDip = 8;
  static constexpr int kAnchorGapDip = 8;   // 图标与面板之间的 8 DIP
  static constexpr int kFlipGapDip = 16;    // 翻转判据里的 "+16"
  static constexpr int kDotsSizeDip = 6;
  static constexpr int kDotsGapDip = 8;
  static constexpr int kDotsBottomDip = 2;
  static constexpr int kDotsBandDip = 18;
  static constexpr int kNudgeStepDip = 8;   // 规则④的 8 DIP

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
};

}  // namespace mf
