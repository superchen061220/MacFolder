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

// ---- B7c 热点②：`IDWriteTextLayout` 前置声明 ----
//   ⚠ 只为在私有区声明一个返回裸指针的成员；**不要**据此在本头文件里调用任何 DWrite 方法。
//     刻意不引入 dwrite.h / wrl/client.h —— 本头文件长期只依赖 windows.h。
struct IDWriteTextLayout;
struct ID2D1Factory1;

#include <cstdint>
#include <string>
#include <vector>

#include "ui/Backdrop.h"
#include "ui/LayoutEngine.h"

namespace mf {

// 单线程 D2D 工厂只在同一 UI 线程内共享，持有者在该线程上创建和销毁。
class SharedD2DFactory {
 public:
  SharedD2DFactory() = default;
  ~SharedD2DFactory() { Reset(); }
  SharedD2DFactory(const SharedD2DFactory&) = delete;
  SharedD2DFactory& operator=(const SharedD2DFactory&) = delete;

  HRESULT Acquire();
  void Reset();
  ID2D1Factory1* Get() const { return ptr_; }
  ID2D1Factory1* operator->() const { return ptr_; }
  explicit operator bool() const { return ptr_ != nullptr; }

 private:
  ID2D1Factory1* ptr_ = nullptr;
};

// 一条要画的东西。**渲染器不认识 IconService / ConfigStore**（依赖倒置）：
// 图标已经由调用方解析成 PNG 路径，渲染器只负责解码 + 落屏。
struct RenderItem {
  std::wstring name;       // 显示名（截断由渲染器按格子宽度处理）
  std::wstring iconPng;    // 图标 PNG 路径；空 → 画占位方块（不静默画成透明）
  bool missing = false;    // A7：失效条目（灰显 + 徽标）
  // ---- B7b-3（F7 / D19）：运行中 ----
  //   由调用方按 `ProcessWatcher` 的口径判定后填进来（渲染器不认识进程表）；
  //   失效条目即使"在跑"也不画点（灰显优先）。
  bool running = false;
};

// ---- D59（2026-10-21）：**浮点矩形**（屏幕坐标，物理像素）----
//   为什么需要（known-issues §57.3「末段整数台阶」）：窗口矩形必须是整数（Win32 的硬约束），
//   而动画后段每帧尺寸变化 <1px ⇒ 窗口 `lround` 后会出现"隔 1~3 帧跳 1px"的台阶。
//   根治不是改时长、也不是取消时长契约，而是**把"窗口取整"与"内容几何"解耦**：
//   窗口仍按整数改尺寸（承载位图），**内容按精确小数缩放/平移**画进去（D2D 抗锯齿天然支持）。
//   ⚠ 它只影响**几何**，不改变窗口矩形本身 —— 命中测试/窗口尺寸仍以整数 `RECT` 为准。
struct FloatRect {
  float left = 0.0f;
  float top = 0.0f;
  float right = 0.0f;
  float bottom = 0.0f;
  bool valid() const { return right > left && bottom > top; }
};

// B7a-2（2026-10-22）：玻璃**背板**类型见 ui/Backdrop.h（`BackdropInput` 是
// `BackdropView` 的别名；字段/生命周期/坐标约定都写在那个头文件里）。

struct RenderInput {
  LayoutResult layout{};                 // 矩形全部来自 LayoutEngine（物理像素）
  std::vector<RenderItem> items{};       // 收起预览从头取，展开从 pageItemOffset 取
  size_t pageItemOffset = 0;             // 已传入单页条目的调用方保持 0
  double pagePosition = -1.0;           // 翻页时的连续页坐标，负值表示静止
  bool collapsed = false;                // 收起态：只画收起块（B4k：块 + 底部标签）
  UINT dpi = 96;
  // ---- B4k（D23）：收起态标签（空 = 不画；矩形来自 layout.labelRect）----
  std::wstring label{};
  int hoverIndex = -1;                   // -1 = 无；展开态鼠标悬停在哪个条目（B7b-2）
  // 悬停胶囊平滑不透明度（0..1，默认 1.0 保持静态探针与既有行为一致；实时交互由 FolderWindow 渐入/淡出）
  float hoverAlpha = 1.0f;
  // ---- B7b-2（2026-10-24）：按压中的条目 ----
  //   -1 = 无；按下时该条目画 `pressFill`（比悬停更深）。默认 pressScale = 1.0 保持静态断言不变；
  //   实时交互期由 FolderWindow 传入微缩与弹簧回弹尺度（仅视觉缩放、严格裁剪在格内，不改变命中几何）。
  int pressIndex = -1;
  int pressAnimIndex = -1;               // 松手回弹期间的条目索引（pressIndex=-1 时有效）
  float pressScale = 1.0f;               // 0.90..1.04，默认 1.0
  // 动态边缘镜面光向偏移（度，范围 [-28, 28]；默认 0 保证静态帧确定性）
  float lightShiftDeg = 0.0f;
  // ---- 2026-10-28（P1-3）：拖入的**插入位**（-1 = 不画）----
  //   为什么放这里：产品早就在算插入位（`FolderWindow::dropIndex_`，OLE 的 DragOver 与
  //   内部拖动都会更新），但**没有任何渲染消费方** ⇒ 用户拖文件到面板上看不到"会插到哪"。
  //   约定：0..itemsOnPage 的**缝隙编号**（与 `b5::InsertionIndexFor` 同口径）；
  //   越界或收起态一律忽略。默认 -1 ⇒ 既有夹具/探针的像素逐字节不变。
  int dropIndex = -1;
  // 内部重排跟随图标（仅内部拖动超过阈值后激活；默认 active=false 保证静态渲染零差异）
  struct InternalDragVisual {
    bool active = false;
    int sourceCell = -1;               // 当前页内源格下标（已翻页时为 -1）
    size_t sourceItemIdx = (size_t)-1; // items 中被拖条目下标
    POINT cursorClient{};              // 客户区指针位置
  };
  InternalDragVisual internalDrag{};
  // ---- B7b-1（2026-10-24）：主题生效后的**内容色**档位 ----
  //   true  = 深色档（白字，现有形态；默认值保证所有既有夹具/探针逐字节不变）
  //   false = 浅色档（近黑字）
  //   ⚠ 只影响"画在玻璃上的内容"（条目名 / 缺图标兜底 / 空态），**不影响玻璃令牌**，
  //     也不影响收起态块下方标签（它画在桌面壁纸上，与系统桌面标签同口径）。
  bool contentDark = true;
#ifdef MF_WITH_PROBES
  enum class InkProbe { Normal, Hidden, White, Black };
  InkProbe inkProbe = InkProbe::Normal;
  bool omitTextShadowForTest = false;  // 对照帧只关展开态文字投影
#endif
  // ---- B4 切片 4：动画 ----
  // expandProgress：1 = 完全展开；0..1 = 展开动画中（透明度 0→1、缩放 0.92→1）。
  // 传 1 时行为与本切片之前完全一致（向后兼容）。
  double expandProgress = 1.0;
  // 网格切换平滑过渡动画（AnimKind::Resize）：不走收起块微预览，玻璃按 viewportF 伸缩。
  bool resizeAnim = false;
  double resizeProgress = 1.0;

  // ---- Apple 对齐试验（2026-10-22，用户选定「控制中心/锁屏」为基准）----
  //   Default = 现有保底材质；AppleFolder = 方向性镜面高光 + 底缘内阴影。
  //   Sample = 直接对齐样板 `@avenra/liquid-glass` 的效果（Avenra 位移 + specular 镜面层
  //            + 样板 CSS 的边线/内外阴影）；产品现行口径。
  enum class GlassStyle { Default, AppleFolder, Sample };
  GlassStyle glassStyle = GlassStyle::Default;

  // ---- B7a-2：背板（可选；无效时走保底路径）----
  BackdropInput backdrop{};

  // ---- iOS 26 重做（2026-10-22）：折射强度（settings.glassStrength，0–1）----
  //   为什么放在这里：玻璃的透镜参数由 `theme::LookForStrength()` 换算（唯一换算点），
  //   而渲染器是唯一知道"这一块玻璃多大、圆角多少"的地方 ⇒ 由它按 (尺寸, 强度) 缓存贴图。
  //   旧路径下这个字段无消费方（Material 侧自己算折射），保留默认值不影响既有行为。
  float glassStrength = 0.5f;

  // ---- D67（2026-10-23）：背景模糊度（settings.backdropBlur，0–1）----
  //   与 glassStrength 分工明确：strength 只换算**透镜带**，blur 只换算**中心磨砂 σ**。
  //   两者在 `theme::LookForStrengthAndBlur` 合成，渲染器只负责"按 (尺寸, 圆角, 观感) 缓存贴图"。
  float backdropBlur = 0.6f;

  // ---- D77c（2026-10-25）：两个此前"写而不读"的滑块终于有消费方 ----
  //   glassOpacity  = 玻璃体不透明度（有背板时 alpha 就是它；越低越透）
  //   veilStrength  = 顶部白纱权重系数（1 = 令牌原值，0.5 = 减半）
  //   ⚠ 默认值取"与既有上屏一致"：opacity 0.85 = 旧的 kGlassBodyOpacity，veil 1.0 = 不减。
  //     产品侧由 FolderWindow 从 settings 传真实值（默认 0.68 / 0.5 ⇒ 比旧形态更透，是用户要的方向）。
  float glassOpacity = 0.85f;
  float veilStrength = 1.0f;

  // ---- G4（2026-10-23）：DComp 模式内容层**不画玻璃体** ----
  //   玻璃由 GPU 玻璃 visual（GpuGlass 直渲）在内容层之下提供；
  //   内容层只画条目/标签/形变内容，玻璃区保持透明 ⇒ 双层合成，不叠加。
  bool noGlassBody = false;

  // ---- 背板序号（2026-10-22）：玻璃贴图的**精确**失效判据 ----
  //   抓帧服务每交付一帧就 +1。渲染器用它判断"玻璃贴图要不要重算"。
  //   ⚠ 不要用"稀疏采样像素"代替：4×4 采样会漏掉"背后有窗口在动但没碰到采样点"的情况，
  //     表现为玻璃停在旧画面上（= 用户看到的"不实时"）。0 表示没有抓帧（保底路径）。
  uint64_t backdropSeq = 0;

  // ---- 2026-10-15：窗口生长 + Launchpad 式内容交叉淡变 ----
  // viewportOverride：**本帧窗口矩形**（屏幕坐标，物理像素）。
  //   背景：Renderer 原本恒以 `layout.widget`（**终态**展开包围盒）为原点出图，
  //   而窗口生长期间窗口矩形每帧在变 ⇒ 位图与窗口尺寸不匹配，ULW 会拉伸/裁切。
  //   非空时以它作为 origin 与出图尺寸；为空时维持旧行为（origin = layout.widget）。
  RECT viewportOverride{};
  // ---- D59：本帧**精确**的动画矩形（浮点，屏幕坐标）----
  //   与 viewportOverride 同时给出时，渲染器把"内容/容器 → 视口"的映射改用**这个浮点矩形**
  //   （不再用整数窗口宽高），于是每帧位移可以是 0.3px 而不是 0/1px —— 修 §57.3 的整数台阶。
  //   ⚠ 语义分工（别混）：
  //     · viewportOverride = **位图尺寸/原点**（必须整数、必须等于当帧窗口矩形，否则 ULW 拉伸）；
  //     · viewportF        = **画进去的几何**（可为小数）⇒ 两者相差 ≤1px，差值区域是透明的。
  //   ⚠ 端点必须与整数矩形**逐值相等**（p=0/p=1 时 FolderWindow 直接给 from/to），
  //     否则 D43/D38 的端点保真（与静止态逐字节相同）会破。
  //   空 ⇒ 退回旧行为（几何 = 整个位图），静止态与翻页恒走这条路。
  FloatRect viewportF{};
  // ---- B7b-4a（2026-10-28）：**外投影**（窗口留边距）----
  //   问题（Renderer.cpp 的老 TODO）：投影必须画在容器**外面**，而本项目的
  //   "窗口矩形 = 内容包围盒" ⇒ 外面没有像素可以画，投影一画就被裁在屏幕外/被 ULW 裁掉。
  //   做法（macOS 窗口阴影的同款思路）：窗口比内容**大一圈**（四周各 marginPx），
  //   那圈像素全是透明底，只用来承载投影；投影 = 7 层圆角描边，**每条描边整条落在容器外**
  //   （中线 = 外沿 − 半步长）⇒ 不需要裁剪，也不会压到玻璃边缘。
  //   ⚠ 代价（登记在 known-issues）：Windows 没有"逐像素 alpha 穿透命中"——
  //     那圈 margin 会**吃掉鼠标**。因为 `HitTestPart` 用的全是内容几何（panel/widget/格子），
  //     落在 margin 里必然判成"面板外部"⇒ 展开态点它等于"点外面"（收起），收起态则什么都不做。
  //   ⚠ 默认 0 ⇒ 出图与既有夹具**逐字节不变**（"窗口矩形 = 包围盒"这条契约退化为 margin=0 的特例）。
  int shadowMarginPx = 0;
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
  // ---- KI-177（D56 · D55 复检整改）：`morphSuppressContainer` / `morphContainerAsPanel` **已删除** ----
  //   起因（D55 独立复检实测，见 known-issues §49 KI-177）：这两个字段是为了让"两趟复合路径"
  //   在容器上不出现"两条轮廓"（KI-116）或"无容器空白帧"（KI-124）而加的，但它们
  //   **只在两趟路径被读取**；而产品恒走单趟路径（`p > 0.02` 提前返回）⇒ **产品路径不可达**。
  //   唯一走到两趟的探针段只有"12 张帧落盘"一条断言 ⇒ 该缺陷可被完整重新引入而三支门禁全绿。
  //   处置：连同**重叠复合分支**与 `morphSingleContent` 开关一并删除（见 Render() 的分派），
  //   只保留服务 `p ≤ 0.02` 端点保真区的那两条单位权短路。
  //   **行为不变证据**：删除后与删除前在**确定性被测量**上逐值/逐字节相同（D56 画面不变对照）。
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
  // ---- KI-177（D56）：`morphSingleContent` 开关**已删除** ----
  //   它原本用来在"单趟内容（产品默认）"与"旧两趟内容"之间切换；两趟复合路径删除后
  //   该开关恒为真、不再有任何作用 ⇒ 一并删除。`Render()` 的形变分派现在只看 `p > 0.02`。
  //   区分"形变单趟"与"静止态渲染"的依据是下面的 `morphT`（>0 才算形变单趟）。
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

// ---- B7b-3b/3c（2026-10-28）：**自绘气泡**的输入与量测 ----
//   一次实现、两处消费：3c 的启动反馈（toast）与 3b 的名称 tooltip 共用同一个窗口类
//   （`ui/BubbleWindow`）与同一个渲染入口。为什么不让气泡自己再建一套 D2D/DWrite/WIC：
//   ① 工厂与字体缓存都要再来一份（A4 的工作集预算只有 40MB）；
//   ② "圆角/描边/省略号截断"的口径必须与面板共用同一份 —— 否则同一句名字在面板里
//      截在第 2 个字、在气泡里截在第 1 个字，用户看到的是"两个不同的名字"。
struct BubbleInput {
  std::wstring text{};
  // 文本最大宽（物理像素）。0 = 不限制（量到自然宽）。
  //   产品侧给"工作区宽 × 0.55"：超长路径（含盘符/多级目录）不许把气泡拉出屏幕。
  int maxTextWidthPx = 0;
  UINT dpi = 96;
  bool dark = true;
};
struct BubbleMetrics {
  int w = 0;              // 位图宽 = 文本宽 + 左右内边距（物理像素）
  int h = 0;              // 位图高 = 行高 + 上下内边距
  int textW = 0;          // 实际分配给文本的宽 = min(自然宽, maxTextWidthPx)
  bool truncated = false; // 自然宽 > maxTextWidthPx ⇒ 画出来带省略号
  bool ok = false;        // 量测成功；false 时 w/h 为 0，调用方**不要**拿它去建窗口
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

  // ---- 2026-11-03（KI-289）：图标**预热** ----
  // 为什么需要（用户上报「打开动画强烈抖动」的一条实测通路）：
  //   `getIcon` 是**同步 WIC 解码**（开文件 + 解码 + Fant 缩放 + 建 D2D 位图），单张 3~20ms。
  //   收起态的 3×3 微预览只用到 9 张，其余条目在**展开的第一帧**才第一次被画到
  //   ⇒ 那几帧里塞进 10~20 次解码 ⇒ 单帧 20~40ms ⇒ 一帧被显示 2~3 个刷新周期。
  //   预热把这段成本挪到"点击之后、动画开始之前"（窗口还停在收起态，用户看到的是块本身）。
  // 返回**本次新解码**的条数（已缓存的跳过）；`rt` 未就绪时返回 0（首帧会照常解码）。
  int PrewarmIcons(const std::vector<std::wstring>& paths, float dpiScale);
  // 供探针：当前图标缓存条数（判"预热真的发生在动画开始之前"，而不是动画里现解）。
  int iconCacheSizeForTest() const;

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

  // ---- 探针用（KI-121 / KI-124）：本帧**实际画下去**的容器审计 ----
  //   为什么必须有它：容器"在不在"**不能只看像素面积** —— 实测"沿对角线数亮带"
  //   在**单容器**的 p=30%/50% 帧上也会数出 4~6 条（条目边框与文字同样在对角线上）。
  //   故改为在**真正绘制容器的那个调用点**记录。
  //   ⚠ KI-177（D56）：`morphContainerGeomEqualForTest()`（"两趟容器几何是否重合"）**已删除** ——
  //     两趟复合路径删除后"一帧画几个容器"结构性恒为 1，那条断言会变成**永远绿**（KI-092 同族）。
  //     `draws` 保留：它是"容器绘制调用真的发生了"的接线层证据，与像素判据互补。
  //   语义：draws = 本帧画了几个容器；形变期正确形态 = draws ≥ 1。
  int morphContainerDrawsForTest() const;
  // ⚠ KI-273（2026-10-30）：**产品每帧都会调用**（Renderer::Render 开头重置审计），
  //   不是测试专用 —— 名字里已去掉 ForTest。删掉它会让 morphContainerAudit 跨帧累积。
  void ResetFrameAudit();
  // ---- KI-266（2026-10-30）：收起态"空位"实际画了几个 ----
  //   为什么用接线判据而不是像素判据：实测像素判据在本项目**不可靠** ——
  //   "块内亮像素占比"被玻璃镜面环（luma 246）污染，阈值永远被抬到 172，
  //   九宫格（0.22 白）够不到 ⇒ 正确画面被判红（"永红夹具"和"永绿夹具"一样危险）。
  //   语义：本帧真实绘制调用里画出的空位个数（0 = 没画），与 `n == 0` 分支同源。
  int emptySlotDrawsForTest() const;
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

  // ---- B7b-3b/3c（2026-10-28）：气泡 ----
  //   只量不画。**与 RenderBubble 共用同一份常量**（字号/内边距/行高），不会两处漂移。
  //   之所以单独暴露：产品要先知道"这句话会不会被截断/多宽"再决定窗口放哪（见 BubbleWindow::PlaceFor）。
  BubbleMetrics MeasureBubble(const BubbleInput& in);
  // 画到 CPU 缓冲（预乘 BGRA，尺寸 = MeasureBubble 的 w/h）。**不建窗口、不碰 ULW** ⇒
  //   `--test-render` 可以在没有任何窗口的情况下逐像素断言它。
  //   metrics 非空时同时回填量测结果（省一次重复排版）。
  bool RenderBubble(const BubbleInput& in, RenderSurface* out, BubbleMetrics* metrics = nullptr);

  // ---- B7b-3b（2026-10-28）：这个名字在格子（cellWpx × cellHpx）里**会不会被截断** ----
  //   判据与绘制**同源**：同一字体档（kNameFontDip × dpi）、同一 nameW = 格宽 − 8·scale、
  //   同一"行数/可用高/字号收缩"（NameLineCapacity / NameAvailHeightPx）。
  //   实现方式：临时建一个 nameFormat 的 layout，宽 = nameW、高给足，量**需要多高**；
  //   超过可用高 ⇒ 面板里必然出现省略号 ⇒ 值得显示气泡。
  //   ⚠ 临时建（不复用 nameFormat）：本函数在**悬停变化时**调一次，不在每帧路径上；
  //     而复用 nameFormat 会与 Render() 的"格式档失效"耦合（DPI 变化时量到旧字号）。
  bool NameTruncatedInCell(const std::wstring& name, int cellWpx, int cellHpx, UINT dpi);

  // ---- D59（2026-10-21）：**接线层**证据 ----
  //   为什么需要（KI-092 同族）：几何层断言只能证明 `GrowRectF` 算出了小数，
  //   证明不了产品路径**真的把它交给了渲染器** —— 若 `UpdateLayeredContent` 忘了赋值
  //   `in.viewportF`，几何断言依旧全绿、屏幕依旧是整数台阶。
  //   本访问器返回**上一次 RenderPass 实际采用**的浮点视口（空 = 该帧没走亚像素路径）。
  FloatRect viewportFForTest() const;

  // ---- 2026-10-31：本帧第 0 个条目的**图标框 / 名称框**（窗口坐标 px）----
  //   为什么需要几何级访问器（D48 的教训，实测两次改动的读数都是 2.50~2.51px）：
  //     原判据是"全帧近白像素质心 − 全帧高饱和像素质心"。而玻璃的**镜面环高光**本身
  //     就是近白像素、且它随容器轮廓移动 ⇒ 量到的是"白色像素整体重心"，同一份文字几何
  //     也能读出 2.5px 的假差。这里直接回填**绘制时真正用的那两个矩形**，
  //     判据于是变成纯几何等式，不再受抗锯齿与高光位置影响。
  //   slot：0 = 形变单趟（nameBoxAt/itemBoxAt）· 1 = 静止/常规面板趟。
  //   返回 false = 该趟没有画带名称的条目（空态、或名称 alpha 为 0）。
  bool lastItemBoxForTest(int slot, float* ix, float* iy, float* isz,
                          float* nx, float* ny, float* nw, float* nh) const;

  // 供探针/自检复核的材质常量（与 UI-v3 token 一一对应，改一处必须同步）
  static constexpr int kPanelRadiusDip = 30;
  static constexpr int kTileRadiusDip = 16;
  static constexpr int kIconRadiusDip = 12;
  static constexpr int kCollapsedRadiusDip = 24;
  static constexpr int kNameFontDip = 11;
  static constexpr int kNameLineDip = LayoutEngine::kContentNameLineDip;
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
  // ---- A-1（2026-12-10）：空态虚线框 = **面板四边内缩 kEmptyDashInsetDip** ----
  //   ⚠ 旧常量 `kEmptyDashWDip=192 / kEmptyDashHDip=92` 是 **UI-v3 版式**（面板底留 28 DIP
  //     的时代）。`LayoutEngine` 把空态改成 2 列 × 1 行、按 D33 的 68 DIP 方形格计算后
  //     **没有任何一方同步** ⇒ 空态面板只有 152×84 DIP，虚线框横向溢出 50px、纵向溢出 30px，
  //     必然被画布硬裁；第二行文字像素行贴死面板下缘（零边距）。10-22 审计的 P1-2 至今未修。
  //   现改为**从面板矩形推导**（不再有独立的宽高常量）⇒ 面板怎么变都不会再溢出。
  //   12 DIP 的取值：面板圆角 kPanelRadiusDip=30，虚线圆角 18，内缩 12 后两者同心（30−12=18）
  //   ⇒ 虚线圆角与面板圆角同圆心，视觉上是"面板往里收一圈"，不会在四角切出面板外。
  static constexpr int kEmptyDashInsetDip = 12;
  static constexpr int kEmptyDashRadiusDip = 18;
  //   文案距虚线框左右各留的空白（DIP）：超宽时按比例缩字号（见 Renderer.cpp 空态段），
  //   缩放下限 kEmptyTextMinShrink —— 低于它宁可折行也不把字缩到看不清。
  static constexpr int kEmptyTextPadDip = 6;
  static constexpr float kEmptyTextMinShrink = 0.72f;
  static constexpr int kEmptyFontDip = 11;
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
  // ---- KI-177（D56）：`BlendSurfaces`（两趟复合用的权重合成）已随重叠复合分支一并删除 ----

  // ---- B7c 热点②（2026-10-20）：`IDWriteTextLayout` 复用 ----
  // 形变期与静止态**共用**这一条实现（原先形变路径与静止路径各写一遍 CreateTextLayout +
  // SetLineSpacing + 截断，D48 的"文字跳 5px"正是两处参数分叉造成的）。
  // 返回 nullptr = 创建失败（调用方据此回退到 DrawText 分支）。
  // return 裸指针（**不转移所有权**；对象由内部缓存持有，调用方只借用于 DrawTextLayout）。
  // 为什么不用 ComPtr 返回：本头文件刻意**不引入** dwrite.h / wrl/client.h（只依赖 windows.h），
  //   把 COM 头带进公共头会让每个使用者多一份编译依赖；改用前置声明 + 裸指针即可。
  // kind：0 = 条目名（nameFormat）· 1 = 块下标签（labelFormat）
  // spacingPx：行距覆盖（≤0 = 不覆盖，用于 labelFormat）
  // 返回 nullptr = 创建失败（调用方据此回退到 DrawText 分支）。
  IDWriteTextLayout* CachedNameLayout(const std::wstring& text, int kind, float w, float h,
                                      float spacingPx);

  struct PaintPass;
  struct Impl;
  Impl* impl_ = nullptr;
  void* d2d_ = nullptr;       // ID2D1Factory1*
  void* dwrite_ = nullptr;    // IDWriteFactory*
};

}  // namespace mf
