#include "ui/Renderer/Impl.h"
#include "common/Log.h"
#include "common/Util.h"
#include "ui/Renderer/PaintPass.h"
#include "ui/Renderer/Geometry.h"

namespace mf {
// ============================================================================
// 2026-10-15 · 窗口生长 + macOS Launchpad 式内容交叉淡变
// ============================================================================
// 为什么需要它（背景，勿删）：
//   用户诉求是"窗口由小变大"，且**固定块的一个角向对角方向扩大**。
//   但块是 ~95×95 正方形、面板是 ~405×550 长方形，宽高比不同 ⇒
//   ① 若把块"拉伸"到面板矩形，块内 3×3 微预览必被拉扁（用户可见的变形）；
//   ② 若把块"等比放大"，它追不上飞快变大的窗口 ⇒ 周围出现大片空白。
//   我此前在这两条路上反复了 7 轮，都是同一个数学矛盾。
//
//   真实系统（macOS Launchpad / Android Launcher3 / iOS Springboard）**不做块形变**：
//   它们的做法是「**容器连续形变 + 内容交叉溶解**」——
//     · 容器（圆角玻璃）按进度连续铺满窗口，始终不透明、无空白；
//     · 块的微预览在前段淡出，面板条目在后段淡入，靠**时间同步**而非几何连续
//       形成"文件夹张开了"的观感。
//   本实现即照此：两趟分别用"块矩形 → 窗口"与"面板矩形 → 窗口"的变换作图，
//   再按归一的权重线性合成 ⇒ 容器不透明度全程连续，内容平滑溶解。
//
// 权重曲线为什么这样取（纯静态函数，供探针逐点断言）：
//   主体是**单层缩放**（面板随窗口缩放），块只作开场。
//   ⚠ 2026-10-15 实测记录（帧率排查）：曾把重叠区（两趟复合 = 单帧成本翻倍）
//     从 [0.15,0.30] 收窄到 [0.18,0.34] 想省帧 —— **实测帧数 11 → 11（无收益）**，
//     说明瓶颈不在"少数重型帧"，而在**每一帧的固定开销**（见 tools/recheck/measure-fps.ps1 与
//     known-issues 的帧率条目）。该改动已还原，不保留无实测收益的"优化"。
float Renderer::BlockAlphaFor(double p) {
  const double a = (p <= 0.15) ? 1.0 : ((p >= 0.30) ? 0.0 : (0.30 - p) / 0.15);
  return (float)a;
}

float Renderer::PanelAlphaFor(double p) {
  const double a = (p <= 0.15) ? 0.0 : ((p >= 0.30) ? 1.0 : (p - 0.15) / 0.15);
  return (float)a;
}

// ---- D41：名称透明度（**与几何同一个进度 t**，不再另起一条时间轴）----
//   取值：t ≤ 0.55 → 0（图标还在飞行，名称不抢注意力）；0.55→0.80 平滑淡入；≥0.80 → 1。
//   为什么是"平滑窗"而不是"硬阈值"：
//     硬阈值（如 `t > 0.6 ? 1 : 0`）会让名称**整块突然出现/消失** ⇒ 内容包络的下缘**跳变**
//     ⇒ 就是用户看到的"间距不等"。平滑窗让包络的变化连续，配合静止的格位即可避免跳变。
//   ⚠ 为什么起点是 0.55 而不是更早：名称在起点态**不存在**，过早出现会与"图标飞向格位"抢注意力。
float Renderer::NameAlphaFor(double t) {
  if (t <= 0.55) return 0.0f;
  if (t >= 0.80) return 1.0f;
  return (float)((t - 0.55) / 0.25);
}

// ---- D43：收起端**标签**透明度（与几何同一个 t）----
//   与 NameAlphaFor 管的是**不同的东西**，故不合并：
//     NameAlphaFor → 展开态的"条目名"（t 0.55→0.80 淡入）
//     LabelAlphaFor → 收起态的"块下方标签"（t 0.00→0.45 淡入，方向相反）
//   ⚠ t=0 必须返回 **1.0**：那是收起端，画面要**逐字节等于**静态收起态（A 方案的目标）。
//     若返回 0，末帧仍缺 123 个白字像素 ⇒ 硬切只剩最后一块。
float Renderer::LabelAlphaFor(double t) {
  if (t <= 0.0) return 1.0f;
  if (t >= 0.45) return 0.0f;
  return (float)((0.45 - t) / 0.45);
}

bool Renderer::Render(const RenderInput& in, RenderSurface* surface) {
  if (!surface) return false;
  ResetFrameAudit();   // 容器审计按"每帧"计（见 Renderer.h 的访问器）
  // ⚠ 必须判空：`ResetFrameAudit()` 内部有 `if (!impl_) return;`，
  //   而这里直接解引用 ⇒ 在 "Renderer 已构造但 Init 未成功/未调用" 的首帧会 AV
  //   （实测：test-widget 等创建真实窗口的支全部 0xC0000005，纯渲染的 test-render 反而不崩）。
  if (impl_) impl_->emptySlotDraws = 0;   // KI-266：空位计数按帧清零
  const bool hasVp = (in.viewportOverride.right > in.viewportOverride.left &&
                      in.viewportOverride.bottom > in.viewportOverride.top);
  const bool hasBlk = (in.morphBlockRect.right > in.morphBlockRect.left &&
                       in.morphBlockRect.bottom > in.morphBlockRect.top);
  // ---- D53：p 允许**超过 1**（弹簧的过冲），只保留 [0, 1.5] 的防御性夹取 ----
  //   ⚠ 旧写法 `expandProgress >= 1 → 1` 把过冲抹平成"终态图"：实测展开 p=1.000~1.015
  //     共 7 帧、收起最后 6/22 帧与静止终态**逐字节相同**（探针逐帧 PNG sha256）。
  //   ⚠ 上界 1.5 与 `Animator::AdvanceTo` 的进度夹取**同值**（那里也夹 1.5），两处一致；
  //     ζ=0.8 的实际峰值是 1.0152，远在界内。
  constexpr double kMaxProgress = 1.5;
  const double p = (in.expandProgress <= 0.0) ? 0.0
                   : ((in.expandProgress >= kMaxProgress) ? kMaxProgress : in.expandProgress);
  // 非形变（静止 / 终态 / 未提供窗口矩形）⇒ 走原路径，输出与改动前**逐字节一致**。
  //   ⚠ p 必须**允许为 0**：p=0 是"形变的起点"，要画的是块本身。
  //     首版误写成 `p <= 0.0` 也走原路径 ⇒ 起点落进"展开态画面板"分支，而窗口此时只有
  //     块那么大、面板矩形远在视口之外 ⇒ 定序帧 p=0 是一张**空白图**（PNG 仅 144 字节）。
  //   ⚠ D53：静态路径的判据由 `p >= 0.999` 收紧为 **`p ∈ [0.999, 1.0]`** ——
  //     p > 1 是**过冲**，必须继续走形变路径（内容按 mt 外推、容器按窗口铺满），
  //     否则过冲段又会退化成终态图（正是本轮修的缺陷）。
  //     `p ≥ 0.999 且 ≤ 1` 仍走静态路径：这是 D43/D48 端点保真契约依赖的那一段
  //     （p=0.999 处形变末帧与静止终态的残差实测 0.42px，走静态路径可让它逐值落在终态）。
  if (!hasVp || !hasBlk || (p >= 0.999 && p <= 1.0)) return RenderPass(in, surface);

  // ⚠ 2026-10-15（修"收回 bug"）：收起动画里 progress 0→1 是"大 → 小"，
  //   而两条权重曲线与"内容端点插值"都是按"小 → 大"定义的（块在前、面板在后）
  //   ⇒ 必须**反过来查**，否则内容交接方向会与窗口生长方向相反（观感很乱）。
  const double pc = in.morphReversed ? (1.0 - p) : p;

  // ---- KI-128 B：形变期"单一内容趟" ----
  // 为什么（用户实测「抽动还有压缩」的根治）：原实现是**两趟内容交叉淡变**（块趟的 3×3 微预览
  //   ↔ 面板趟的带标签条目）。两趟是**不同布局**，即使等比对齐尺寸也会"重影"。
  //   这里改成**只画一趟**：容器仍由面板几何独家提供（铺满窗口，KI-124），
  //   内容按"微预览位 → 面板格位"**逐条目插值**（同一张图标位图 ⇒ 图标真的"飞"到网格位）。
  // 固定画布上，从第一帧起使用同一套标签定位与淡出曲线。
  // 展开起点 p=0（pc=0）仍保留静态收起端点；收起起点 p=0（morphReversed=true，pc=1）必须走单趟
  // 并带入 morphT=pc=1，不能落进 morphT=0 的旧 panelPass，否则收起首帧会瞬间闪成缩小后的收起块再跳回。
  if (in.morphReversed || p > 0.02 || (p > 0.0 && in.viewportF.valid())) {
    RenderInput s = in;
    s.collapsed = false;
    s.expandProgress = 1.0;              // 不在 RenderPass 里再施加旧的缩放/淡变
    s.morphFillFrom = in.layout.panel;   // 容器用"面板 → 窗口"的铺满变换（KI-124）
    // ⚠ 插值进度必须**与内容交接同向** ⇒ 用 pc（收起时 = 1-p）。
    //   漏掉这一条 = 收起时图标反而在"长大" ⇒ 用户实测「收缩过程中内部会出现混乱」的根因，已修。
    s.morphT = pc;
    return RenderPass(s, surface);
  }

  const float ba = BlockAlphaFor(pc);
  const float pa = PanelAlphaFor(pc);

  // 收起趟：块**同样按当前窗口缩放**绘制（与面板趟共用同一足迹 ⇒ 重叠区不会错位）
  const double pForLabel = pc;
  auto blockPass = [&]() {
    RenderInput s = in;
    s.collapsed = true;
    s.expandProgress = 1.0;          // 不要在 RenderPass 里再施加旧的内容缩放/整幅淡变
    s.morphFillFrom = in.morphBlockRect;   // 收起态包围盒 → 当前窗口
    // ⚠ 必须把几何换成**收起态的块/标签**：展开态下 layout.icon 是锚点格（本机 120px）、
    //   labelRect 为空，直接拿去画会得到"120×120 方块、无标签"的起点（实测像素 8637 vs
    //   收起态 3957）。收起态几何由 LayoutEngine **无条件**产出（collapsedIconRect 等）。
    // ---- D46：这里**试过**把容器矩形改成 `collapsedIconRect ∪ collapsedLabelRect`，
    //   结果是**错的、已回退**（如实留痕，免得后人再试一遍）：
    //     `collapsedLabelRect` 是"标签的**可用槽位**"（D39 起被夹进 95px 方框，实测约 95 宽），
    //     不是"标签文字的实际包围盒"；与块取并集后容器涨到 ~97x87，而静止收起态的容器是
    //     **62x83** ⇒ p=0 帧的不透明像素 3977 → **7797**，D43 端点保真当场报红。
    //   ⇒ 静止收起态用的是**收起布局里的 `layout.icon`**（一个"块∪标签"的**紧**包围盒），
    //     它既不是块、也不是"块∪标签槽位"。要真正对齐三者，得让 LayoutEngine 额外产出
    //     "收起态**容器**矩形"这一项（单一真源）；那属下一步的布局改动，本轮先不动。
    s.layout.icon = in.layout.collapsedIconRect;
    s.layout.labelRect = in.layout.collapsedLabelRect;
    // ⚠ 形变**一旦开始就不再画标签**：它是"收起态"的装饰，若随窗口放大，
    //   p≈0.2 会出现一行被放大到巨大的"文件夹"字样压在面板上（实测观感杂乱）。
    //   但 **p=0 必须保留**：那一帧要与收起态**逐字节相同**（探针有硬断言），
    //   所以只在 p 明显大于 0 时才清掉。
    //   ⚠⚠ D46 修正：阈值由 `> 0.02` 改为 **`> 0.0`**。原因（实测，逐帧硬判据抓出）：
    //     在 p ∈ (0, 0.02] 这段**两趟路径**里，容器是**块**（约 63x63），而标签被画在块**下方**
    //     ⇒ 标签整个落在玻璃外面（实测 p=2%：容器 63x63、内容 51x78 ⇒ **下边越出 22px**）。
    //     那正是用户报的"内部没有待在外框里面"在动画最开头那一帧的表现。
    //   为什么这样改是安全的：`pForLabel > 0.0` 在 **p=0 仍为假** ⇒ 起点帧保留标签，
    //     D43 的"起点/终点与静止态一致"契约不受影响；而 p>0 起标签交给
    //     单趟路径的 `LabelAlphaFor(t)` 平滑淡出（两趟路径只覆盖 p ≤ 0.02）。
    if (pForLabel > 0.0) {
      s.layout.labelRect = RECT{};
      s.label.clear();
      // ⚠ KI-177（D56）：这里原本写着"容器改由面板几何提供（KI-124）"并置 `morphContainerAsPanel`。
      //   该开关只在两趟复合路径被读取，而产品恒走单趟路径 ⇒ 不可达，已随重叠复合一并删除。
      //   单趟路径的容器由上面的 `s.morphFillFrom = in.layout.panel` 独家提供（铺满窗口）。
    }
    return s;
  };
  // 面板趟：面板**按当前窗口缩放**绘制（用户口径"以原窗口为基础放大缩小"）
  auto panelPass = [&]() {
    RenderInput s = in;
    s.collapsed = false;
    s.expandProgress = 1.0;
    s.morphFillFrom = in.layout.panel;   // 面板矩形 → 当前窗口 ⇒ 内容随窗口缩放
    s.morphT = pc;
    return s;
  };

  if (pa <= 0.001f) {                 // 前段：只有块
    return RenderPass(blockPass(), surface);
  }
  if (ba <= 0.001f) {                 // 后段：只有面板（内容随窗口缩放）
    return RenderPass(panelPass(), surface);
  }
  // ---- KI-177（D56）：「重叠区两趟复合」**已删除** ----
  //   它只在 `p > 0.02 且 morphSingleContent=false` 时才可达；而产品恒走单趟路径
  //   （上面 `p > 0.02` 的提前返回），`morphSingleContent=false` 只由探针的一个"对照帧"段落设置
  //   （该段已随本轮删除，其唯一断言只是"12 张帧落盘"）⇒ D55 复检判定为**不可达分支**。
  //   ⇒ 本函数剩余部分只服务 **p ≤ 0.02 的端点保真区**：那一帧必须与静止收起态**逐字节相同**。
  //     在该区间里 `BlockAlphaFor`/`PanelAlphaFor` 必有一侧 ≤ 0.001（两条曲线的转折点 0.15/0.30
  //     都远在 p ≤ 0.02 之外）⇒ 上面两条短路**必有一条命中**，走不到这里。
  //   ⚠ 兜底不许静默出半张图：真走到这里说明"权重曲线被改坏了"，记错误日志并退化为块趟。
  Log::Error(L"Renderer: 形变权重出现重叠区（两趟复合已删除）—— 权重曲线或分派被改坏");
  return RenderPass(blockPass(), surface);
}

using namespace drawing;

// 调色板颜色（0–1 分量）→ D2D 颜色；`a` 单独给 = 各调用点的透明度梯度（失效 0.60 / nameAlpha）
D2D1_COLOR_F Renderer::PaintPass::PaletteColor(const theme::Rgba& c, float a) { return RgbaF(c.r, c.g, c.b, a); }

// 名称与空态共用柔化自适应字影，深色档高可读四向轻描边 + 微下落影，浅色档柔和浅白提亮光晕。
void Renderer::PaintPass::DrawContentText(IDWriteTextLayout* layout, float x, float y,
                           const theme::Rgba& ink, float opacity) {
#ifdef MF_WITH_PROBES
  if (!in.omitTextShadowForTest)
#endif
  {
    if (in.contentDark) {
      const float halo = 0.36f * opacity;
      const float offset = 0.70f * scale;
      brush->SetColor(Rgba(0, 0, 0, halo));
      for (const auto point : {D2D1::Point2F(x - offset, y), D2D1::Point2F(x + offset, y),
                               D2D1::Point2F(x, y - offset), D2D1::Point2F(x, y + offset)}) {
        rt->DrawTextLayout(point, layout, brush.Get());
      }
      brush->SetColor(Rgba(0, 0, 0, 0.28f * opacity));
      rt->DrawTextLayout(D2D1::Point2F(x, y + 0.95f * scale), layout, brush.Get());
    } else {
      const float halo = 0.34f * opacity;
      const float offset = 0.65f * scale;
      brush->SetColor(Rgba(255, 255, 255, halo));
      for (const auto point : {D2D1::Point2F(x - offset, y), D2D1::Point2F(x + offset, y),
                               D2D1::Point2F(x, y - offset), D2D1::Point2F(x, y + offset)}) {
        rt->DrawTextLayout(point, layout, brush.Get());
      }
    }
  }
#ifdef MF_WITH_PROBES
  using Ink = RenderInput::InkProbe;
  if (in.inkProbe == Ink::Hidden) return;
  if (in.inkProbe == Ink::White) brush->SetColor(Rgba(255, 255, 255, 1.f));
  else if (in.inkProbe == Ink::Black) brush->SetColor(Rgba(0, 0, 0, 1.f));
  else
#endif
    brush->SetColor(PaletteColor(ink, opacity));
  rt->DrawTextLayout(D2D1::Point2F(x, y), layout, brush.Get());
}

// 图标解码 + 缓存（展开态与收起态**共用**）。
// ⚠ 收起态分支原来**只查缓存、从不解码** → "先画收起态"时微预览永远是空的。
//   首次运行靠**视觉回验**抓到（9 格全是我那条"缺图标"占位块），而像素断言当时看不见它
//   —— 因为"首格图标 ≥2 色"被 1px 描边的抗锯齿喂饱了。
//   逐级 hr 都留日志，避免"图标没画出来"退化成无法定位的沉默。
// KI-289：解码/缓存逻辑抽到 GetIconCached（同一实现，探针预热路径复用它，避免两份分叉）
ComPtr<ID2D1Bitmap> Renderer::PaintPass::GetIcon(const std::wstring& path) {
  return owner.impl_->GetIconCached(rt, scale, path);
}
}  // namespace mf
