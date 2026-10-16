#pragma once
// MacFolder · ui/Renderer.h
// B4 切片 2：D2D 1.1 + DirectWrite 渲染，输出**纯 CPU 的预乘 BGRA 缓冲**。
//
// 为什么"渲染到内存而不是直接渲染到窗口"（关键设计决定）：
//   · 命中测试、截屏/自证、动画中间帧都需要"同一份像素"能被**反复取用与断言**；
//   · 分层窗口最终必须走 `UpdateLayeredWindow`（B1 路线 1），它本来就吃 DIB —— 内存缓冲天然对接；
//   · 于是**渲染器可以脱离窗口被测**：`--test-render` 不需要任何窗口就能断言"圆角真的透明、
//     图标真的有内容、文字真的画上了"，把"观感"变成可判定的像素事实。
//
// 本切片的材质口径（照 [UI-v3 §3.1/§5] 的 token，不自行发明数值）：
//   面板 = 深色可读性罩 `rgba(16,17,22,.30)→rgba(16,17,22,.16)` + 染色 `rgba(255,255,255,.07)`
//          + 1px `--glass-line = rgba(255,255,255,.34)` 亮边；圆角 30 DIP
//   收起态图标底 = `rgba(16,17,22,.24)→rgba(16,17,22,.10)`，圆角 24 DIP
//   条目 = 格子 92×92 / 圆角 16；图标 48 / 圆角 12 / 1px 内描边 `rgba(255,255,255,.16)`
//   名称 = `#fff`、11 DIP / 行高 14、**最多 2 行 + 末尾截断（D5）**
//   失效条目 = 图标透明度 .42 + 右上角 15px `#ffb020` 圆形徽标（深色 "!"）
//   空态 = 虚线框 192×92 / 圆角 18 / `1px dashed rgba(255,255,255,.34)` + 两行提示文案
//   ⚠ **投影（`--drop`）、悬停/按压反馈、主题浅色、grayscale 文字效果**不属本切片：
//      双层阴影与主题在 B7b，效果链在 B7a-2（本片先只做深色、无投影）。

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "ui/LayoutEngine.h"

namespace mf {

// 一条要画的东西。**渲染器不认识 IconService / ConfigStore**（依赖倒置）：
// 图标已经由调用方解析成 PNG 路径，渲染器只负责解码 + 落屏。
struct RenderItem {
  std::wstring name;       // 显示名（截断由渲染器按格子宽度处理）
  std::wstring iconPng;    // 图标 PNG 路径；空 → 画占位方块（不静默画成透明）
  bool missing = false;    // A7：失效条目（灰显 + 徽标）
};

struct RenderInput {
  LayoutResult layout{};                 // 矩形全部来自 LayoutEngine（物理像素）
  std::vector<RenderItem> items{};       // 与 layout.cells[0..itemsOnPage) 一一对应
  bool collapsed = false;                // 收起态：只画收起块（B4k：块 + 底部标签）
  UINT dpi = 96;
  // ---- B4k（D23）：收起态标签（空 = 不画；矩形来自 layout.labelRect）----
  std::wstring label{};
  int hoverIndex = -1;                   // 预留（B7b 悬停）；本切片忽略
  // ---- B4 切片 4：动画 ----
  // expandProgress：1 = 完全展开；0..1 = 展开动画中（透明度 0→1、缩放 0.92→1）。
  // 传 1 时行为与本切片之前完全一致（向后兼容）。
  double expandProgress = 1.0;

  // ---- 2026-10-15：窗口生长 + Launchpad 式内容交叉淡变 ----
  // viewportOverride：**本帧窗口矩形**（屏幕坐标，物理像素）。
  //   背景：Renderer 原本恒以 `layout.widget`（**终态**展开包围盒）为原点出图，
  //   而窗口生长期间窗口矩形每帧在变 ⇒ 位图与窗口尺寸不匹配，ULW 会拉伸/裁切。
  //   非空时以它作为 origin 与出图尺寸；为空时维持旧行为（origin = layout.widget）。
  RECT viewportOverride{};
  // morphBlockRect：形变**起点** = 收起态包围盒（块∪标签）。
  //   与 viewportOverride 同时有效且 expandProgress ∈ (0,1) 时，Renderer 走"形变"路径：
  //   容器（圆角玻璃）按进度铺满窗口（连续几何），内容（微预览 ↔ 面板条目）交叉淡变。
  //   这是 macOS Launchpad 的做法：**容器连续形变、内容溶解**，而不是"块被拉伸"。
  //   为空时（默认）行为与本切片之前完全一致。
  RECT morphBlockRect{};
  // morphFillFrom：**内部字段**，由 Render() 在形变分派时设置，调用方不要直接赋值。
  //   非空 ⇒ 把该矩形映射到整个 viewport（= 内容**随窗口缩放**）。
  //   2026-10-15 用户口径「以原窗口为基础放大缩小」即由此实现：
  //     面板按当前窗口矩形缩放绘制 ⇒ 小窗口时看到的是"缩小的面板"（观感就是一个迷你文件夹），
  //     随窗口长大而整体放大。**单层、无交叉淡变 ⇒ 不存在重影**。
  RECT morphFillFrom{};
  // morphReversed：**内部字段**。收起动画里 progress 0→1 表示"大 → 小"，
  //   而内容交叉淡变的曲线是按"小 → 大"定义的（块在前、面板在后）；
  //   ⇒ 收起时必须把曲线**反过来查**（用 1-p），否则内容交接方向会与窗口相反。
  bool morphReversed = false;
  // morphSuppressContainer：**内部字段**。形变期抑制**收起态容器**（圆角底+描边），
  //   只让块贡献它的**内容**（3×3 微预览）。
  //   ⚠ 2026-10-15（KI-124 复检实测）：单独用它**不够** —— 面板趟权重为 0 的那一段
  //     （p ∈ (0.02, 0.15)）整帧就**没有容器**（实测 edgeMin=0、不透明像素 4431→1611，
  //     到 p=0.20 才弹回 26742）⇒ 动画开头"玻璃闪一下没了"。现已被 morphContainerAsPanel 取代。
  bool morphSuppressContainer = false;
  // morphContainerAsPanel：**内部字段**。形变期让**收起趟**也画"面板几何"的容器 ——
  //   与面板趟**完全同一个**圆角矩形（同一局部矩形 + 同一变换）⇒ 两趟的容器在 viewport 里**重合**，
  //   按归一权重合成后仍是**那一个**容器（wa + wb = 1）：
  //   既不会出现"两条不同半径的轮廓"（KI-116 的病），也不会出现"无容器空白帧"（KI-124 的病）。
  //   实测依据见 tools/recheck/anim-gate-proof.ps1 与该轮复检报告。
  bool morphContainerAsPanel = false;
  // morphScale：形变期**内容**的缩放模型（KI-128 候选；**不影响容器** —— 容器始终铺满窗口，见 KI-124）。
  //   起因（用户实测）：「过渡过程中会出现抽动还有压缩」。真机几何实测：现状是**逐轴铺满**，
  //   块趟在 p=25% 被纵向拉伸 **+25%**、面板趟被压扁 **−15%**，两趟同时可见 ⇒ 看着就是"抖+挤"。
  //   · Fill（默认，= 现状）：fx = W/srcW, fy = H/srcH（非等比）
  //   · Contain：等比取**小**倍率（内容不裁切，容器边缘露出玻璃）
  //   · Cover  ：等比取**大**倍率（内容铺满，超出部分裁掉）
  //   ⚠ 三方都必须在**两端**退化为恒等（p=0 窗口==收起包围盒、p=1 窗口==面板）—— 否则端点帧
  //     就不再与静止态逐字节相同（探针有硬断言）。
  enum class MorphScale { Fill, Contain, Cover };
  // ⚠ 2026-10-15（KI-128）**产品默认已翻为 Contain**：用户实测「过渡过程中会出现抽动还有压缩」，
  //   真机几何实测现状 Fill 会让块趟纵向拉伸 +25%、面板趟压扁 −15%，两趟内容尺寸比 0.84。
  //   Contain = 等比取小（内容不裁切、不形变；两趟尺寸比自动对齐到 ≈1.0）；
  //   代价 = 形变期内容等比内缩，容器边缘露出一点玻璃（容器本身不受影响，仍铺满窗口）。
  //   Cover 实测**会裁掉内容**（顶部条目被切）⇒ 不采用。对照件见
  //   docs/evidence/B7c-morph-scale-models-20261015.png（三模型 × 5 进度，真实渲染帧）。
  MorphScale morphScale = MorphScale::Contain;
  // morphSingleContent（KI-128 B，**产品默认开**）：形变期**只画一趟内容**。
  //   起因：交集区里两趟画的是**两种不同布局**（块趟 3×3 微预览 / 面板趟带标签条目），
  //   即使等比对齐了尺寸，仍会"重影"。本开关让形变期改为一趟：
  //   每个图标的矩形在"微预览位 → 面板格位"之间**逐条目插值**（同一张图标位图），
  //   条目名在后段淡入；容器仍由面板几何独家提供（铺满窗口，KI-124）。
  //   ⚠ p ≤ 0.02 不走这条路（那一帧必须与收起态**逐字节相同**）—— 见 Render() 的分派。
  bool morphSingleContent = true;
  // morphT：**内部字段**，单一内容趟用的插值进度（0→1）。由 Render() 在分派时写入。
  //   ⚠ 它同时是"**本趟就是单一内容趟**"的标记：只有 Render() 的单一内容分支会把它写成 >0
  //     （那条分支只在 p>0.02 的形变期进入）⇒ RenderPass 用它区分"形变单趟"与"静止态渲染"。
  //     不加这个标记的话，静止态（morphSingleContent 默认为 true）会误走插值分支而**不画条目**
  //     —— 门禁当场抓到（test-render 8 条 FAIL：首格图标颜色数=2、失效徽标像素=0）。
  double morphT = 0.0;
};

struct RenderSurface {
  int w = 0;
  int h = 0;
  std::vector<uint8_t> bgra;   // **预乘 alpha**，top-down，stride = w*4
  const uint8_t* Px(int x, int y) const {
    return bgra.data() + ((size_t)y * (size_t)w + (size_t)x) * 4;
  }
  uint8_t AlphaAt(int x, int y) const { return Px(x, y)[3]; }
  bool InBounds(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h; }
};

class Renderer {
 public:
  Renderer() = default;
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  // 幂等：反复调用只建一次工厂。COM 必须由调用方先初始化（main 已做，见 ComScope）。
  bool Init();
  void Shutdown();
  bool ready() const { return d2d_ != nullptr && dwrite_ != nullptr; }

  // 渲染成 CPU 缓冲。surface 的尺寸 = viewportOverride（有）否则 layout.widget 的宽高。
  // 失败返回 false 并写 log（不抛、不静默返回空图）。
  bool Render(const RenderInput& in, RenderSurface* surface);

  // 交叉淡变的权重曲线（2026-10-15，供探针逐点断言；纯静态函数）。
  //   块（微预览）在前段淡出、面板内容在后段淡入，中间重叠区形成溶解。
  static float BlockAlphaFor(double progress);   // 1 → 0
  static float PanelAlphaFor(double progress);   // 0 → 1
  // ---- D41：名称透明度（**与几何同一个进度 t**）----
  //   为什么单列出来：原先名称 alpha 是对 t 再做一次**独立的线性重映射**（0.40→0.66），
  //   等于让名称走**另一条时间轴** ⇒ 与几何错配（实测收起时下留白跳 26px）。
  //   抽成函数是为了让探针能断言"名称与几何同相"，并做破坏性验证。
  static float NameAlphaFor(double t);           // 0 →（t 0.55→0.80 平滑窗）→ 1
  // ---- D43：收起端**标签**透明度（与几何同一个 t）----
  //   与 NameAlphaFor 管的是**不同的东西**（条目名 vs 块下标签），故不合并成一个函数。
  //   ⚠ `LabelAlphaFor(0)` 必须返回 1.0 —— 收起端要**逐字节等于**静态收起态
  //     （A 方案的目标）；返回 0 会剩最后一块硬切（123 个白字像素）。
  static float LabelAlphaFor(double t);          // t 0.00→0.45 平滑窗（收起端）

  // ---- 形变期的**尺度审计**（D34 · 2026-10-16，用户上报「内部缩放和外框缩放不同步」）----
  //   为什么另开一套（而不是继续用像素量）：像素量只能得到"外框多大/图标多宽"，
  //   而"同步"的定义是**两个尺度相等**：外框尺度 = 窗口/终态窗口，内容尺度 = 内容映射的等比因子。
  //   这两个量在渲染器内部是**现成的**，直接记下来比事后从像素反推可靠得多
  //   （此前两版像素夹具都因"取样进度来源不同"而误报，见 probe 里的自纠注释）。
  //   语义：valid = 本帧确实走了形变路径；frameScale = 窗口边长/终态面板边长；
  //         contentScale = 内容映射所用的等比因子（contain）；frameAspect = 窗口宽/高。
  struct MorphScaleAudit {
    bool valid = false;
    float frameScale = 0.0f;     // 外框尺度（相对终态面板）
    float contentScale = 0.0f;   // 内容尺度（渲染器实际用的等比因子）
    float frameAspect = 0.0f;    // 窗口宽高比（不变量：形变期应恒等于终态面板的宽高比）
  };
  MorphScaleAudit morphScaleAuditForTest() const;
  void resetMorphScaleAuditForTest();

  // ---- 探针用（KI-121 / KI-124）：本帧**实际画下去**的容器几何审计 ----
  //   为什么必须有它：容器"是否唯一"**无法用像素可靠判定** —— 实测"沿对角线数亮带"
  //   在**单容器**的 p=30%/50% 帧上也会数出 4~6 条（条目边框与文字同样在对角线上）。
  //   故改为在**真正绘制容器的那个调用点**记录几何（viewport 坐标的 (l,t,r,b) + 半径）。
  //   语义：draws = 本帧画了几个容器；若 draws ≥ 2，Equal = 它们是否**同一个几何**。
  //   形变期正确形态 = draws ≥ 1 且（draws < 2 或 Equal）。
  int morphContainerDrawsForTest() const;
  bool morphContainerGeomEqualForTest() const;
  void resetMorphAuditForTest();
  // ---- D46：容器几何的**完整读回**（不只是"相等吗"）----
  //   为什么需要（用户：「尽量让内部始终在外框里面」）：
  //     "内容有没有跑出容器"要拿**容器的精确矩形**去比，而它**无法从像素可靠反推** ——
  //     实测用"低饱和不透明像素"当玻璃掩码会被**图标的抗锯齿边缘**污染
  //     （那些边缘同样是低饱和），于是容器 bbox 被撑到约等于内容 bbox，越界被掩盖
  //     （本轮实测：像素法报"2/29 帧仅越出 2~3px"，而目视明显越出 —— 夹具撒谎）。
  //   ⇒ 照 KI-102 的招牌做法：在**真正绘制容器的那个调用点**记下几何，探针直接读。
  //   返回 viewport 坐标的 (l,t,r,b) 与半径；valid=false 表示本帧没画过容器。
  struct MorphContainerAudit {
    bool valid = false;
    float l = 0.0f, t = 0.0f, r = 0.0f, b = 0.0f, rx = 0.0f, ry = 0.0f;
  };
  MorphContainerAudit morphContainerAuditForTest() const;

  // 把预乘 BGRA 编码为 PNG（WIC）。用于探针自证与人工查看。
  static bool SavePng(const std::wstring& path, const RenderSurface& s);

  // 供探针/自检复核的材质常量（与 UI-v3 token 一一对应，改一处必须同步）
  static constexpr int kPanelRadiusDip = 30;
  static constexpr int kTileRadiusDip = 16;
  static constexpr int kIconRadiusDip = 12;
  static constexpr int kCollapsedRadiusDip = 24;
  static constexpr int kNameFontDip = 11;
  static constexpr int kNameLineDip = 14;
  // ---- D32 方形口径：条目名**最多能放几行**（1 = 只放一行，末尾省略号）----
  //   为什么需要它：桌面纵向格步 128 里那 33px 就是**给名称行**的；方形口径把格高压到
  //   `min(95,128) = 95` 之后，垂直预算 = 图标偏移 7 + 图标 60 + 间隙 5 + 名称两行 35 = 107 > 95
  //   ⇒ **两行名称必然越过格底压到下一行**（实测：8/9 个格子各溢出 ~230 个文字像素，合计 1827）。
  //   本函数按**真实格高**算能放几行：放得下 2 行仍画 2 行（非方形口径行为不变），放不下就 1 行。
  //   参数：cellH = 格子高度（px）；iconPx = 图标边长（px）；scale = dpi/96。
  //   ⚠ 不能用"绘制层裁剪"代替本函数：本渲染器实测 PushLayer 会让 DrawBitmap 零输出
  //     （见 Renderer.cpp 里那条 2026-10-13 的实测注释），所以只能从**排版层面**限行数。
  static int NameLineCapacity(int cellH, int iconPx, float scale);
  // ---- D33：名称**实际可用高度**（px）----
  //   格高不够时"限行数"不足以避免越界（行数下限是 1，而一行 17.5px 在格高 85px 下也放不下）
  //   ⇒ 调用方按本函数给出的高度把行高/字号等比收缩，保证名称**始终落在格内**。
  static float NameAvailHeightPx(int cellH, int iconPx, float scale);

  // ---- D36：展开态"内容块在格内的纵向几何"（单一真源）----
  //   ⚠ 这两个函数是**唯一**允许推导"展开态纵向位移"的地方：产品绘制、探针断言、
  //     LayoutEngine 的面板边距取值，三者都必须从这里取（KI-102 同族教训：
  //     在第二处重新推导同一几何 ⇒ 产品改了而断言仍绿）。
  //   ContentBlockHeightPx：格内"图标 + 间隙 + 一行名称"的纵向总高（px）。
  static float ContentBlockHeightPx(float scale);
  //   ExpandedIconOffsetY：把上述内容块在**格内**垂直居中后的图标顶偏移（px）。
  //     旧口径"贴顶 + kCollapsedTopPadDip"是**收起态**语义，展开态不得沿用（D36 根因）。
  static float ExpandedIconOffsetY(float cellH, float scale);
  //   展开态"内容包络 → 面板边"的上/下留白（px）。**判据与绘制同源**：
  //   探针断言"上下留白相等"时必须调这里，不能自己重写一遍算式（否则是同义反复的假绿）。
  static float ExpandedInsetTopPx(int marginPx, float cellH, float scale);
  static float ExpandedInsetBottomPx(int marginPx, float cellH, float scale);
  static constexpr int kIconDip = 48;
  static constexpr int kEmptyDashWDip = 192;
  static constexpr int kEmptyDashHDip = 92;
  static constexpr int kEmptyDashRadiusDip = 18;
  // B4k：收起态标签字号（LayoutEngine::kLabelFontDip 同步，改一处必须两处）
  static constexpr int kLabelFontDip = 12;

 private:
  // 单趟渲染（原有实现整体迁入）。Render() 负责分派：静止/终态 → 单趟；
  //   形变中 → 按内容交叉淡变决定"单趟"还是"两趟复合"（见 Render 实现注释）。
  bool RenderPass(const RenderInput& in, RenderSurface* surface);
  // 容器绘制审计：在**真正绘制容器的位置**调用（viewport 坐标 + 半径）。
  void AuditContainer(float l, float t, float r, float b, float rx, float ry);
  // D34：在**真正算内容变换的位置**记录两个尺度（见头文件 MorphScaleAudit 说明）。
  void AuditMorphScale(float frameScale, float contentScale, float frameAspect);
  // 两块同尺寸预乘缓冲按权重线性合成（wa + wb 归一到 1，保持整体不透明度连续）。
  static void BlendSurfaces(const RenderSurface& a, const RenderSurface& b,
                            float wa, float wb, RenderSurface* out);

  struct Impl;
  Impl* impl_ = nullptr;
  void* d2d_ = nullptr;       // ID2D1Factory1*
  void* dwrite_ = nullptr;    // IDWriteFactory*
};

}  // namespace mf
