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
  RECT anchor{};          // 物理像素：收起态图标矩形（96 DIP 见方）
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
  RECT icon{};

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

  // DIP → 物理像素（四舍五入；dpi=96 时恒等）
  static int ScaleDip(int dip, UINT dpi) {
    return (int)((dip * (double)dpi / 96.0) + (((dip * (double)dpi / 96.0) >= 0) ? 0.5 : -0.5));
  }

  static LayoutResult Compute(const LayoutInput& in);
};

}  // namespace mf
