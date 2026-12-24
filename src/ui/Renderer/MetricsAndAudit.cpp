#include "ui/Renderer/Impl.h"
#include "common/Log.h"
#include "common/Util.h"

namespace mf {

// ---- 容器绘制审计（供探针判"容器是否在场"）----
//   ⚠ 必须在**真正绘制容器的那一行**调用（传的就是画下去的那个几何），不得另算一份 ——
//     照 KI-102 教训：钩子读缓存或自己重算 ⇒ 产品坏了而断言仍报 OK（假绿）。
void Renderer::AuditContainer(float l, float t, float r, float b, float rx, float ry) {
  if (!impl_) return;
  // D46：把**第一次**画下的几何完整存一份供探针读回（"内容 ⊆ 容器"断言用它）。
  if (impl_->auditDraws == 0) {
    impl_->auditRect[0] = l; impl_->auditRect[1] = t;
    impl_->auditRect[2] = r; impl_->auditRect[3] = b;
    impl_->auditRect[4] = rx; impl_->auditRect[5] = ry;
    impl_->auditRectValid = true;
  }
  // ---- KI-177（D56）：`auditGeom`/`auditEqual`（"两趟容器几何是否重合"）**已删除** ——
  //   两趟复合路径删除后一帧结构性只画一个容器，该量恒为真（永远绿的断言，KI-092 同族）。
  ++impl_->auditDraws;
}

// ---- D36（2026-10-16 用户：「优化缩放过程中出现的不等距问题」）----
//   **内容块高**：一个格子内"图标 + 间隙 + 名称行"占的纵向高度（px）。
//   为什么必须单独抽出来、且**只能有一处实现**：
//     展开态的"格内纵向偏移"与"面板边距 M"都必须由**这一个量**推出。此前两处各推一遍 ——
//       · M 由 `⌈(S − 图标)/2⌉` 推（只考虑图标）；
//       · iconOffY 却沿用**收起态**口径（块贴格顶、下方留名称）。
//     两者依据不同的量 ⇒ 必然打架（KI-102 同族教训：不许在第二处重新推导同一几何）。
//   实测（120dpi，S=85，图标 60）：内容块高 = 60 + 5 + 18 = 83px，几乎占满 85px 格高
//     ⇒ 格内居中偏移 = ⌊(85 − 83)/2⌋ = 1px（内容几乎顶格）。
//   为什么"8 DIP 内边距下限"没把它撑开：下限是约束**面板边距 M** 的，不是约束格内偏移的；
//     M 在 D36 后由 `max(kPadMinDip, ⌈(S − 内容块高)/2⌉)` 推 ⇒ 本机 = max(10, 1) = 10px，
//     而格内偏移 = 1px ⇒ 上留白 = 10 + 1 = 11、下留白 = 10 + 1 = 11（相等）。
//   ⚠ 两处必须**同一个算式**：M 在 LayoutEngine（DIP 常量 → px），格内偏移在这里（scale）。
//     为此 LayoutEngine 加了 kContentNameGapDip / kContentNameLineDip 两个常量与这里同值；
//     改一处必须改两处，已在两侧注释互相点名（KI-102 同族教训）。
float Renderer::ContentBlockHeightPx(float scale) {
  // ⚠⚠ 不在这里重推算式，而是**换算成 px 后调 LayoutEngine 的唯一实现**
  //   —— 我最初在这里写 float 算式，实测与引擎在 120dpi 下差 0.5px（82.5 vs 83），
  //      对抗性输入下会让 M 差 1px（见 LayoutEngine.h 的 D36 注释）。
  //   scale → dpi 反推：dpi = scale × 96（scale 就是 dpi/96，探针与产品都这么算）。
  const UINT dpi = (UINT)(scale * 96.0f + 0.5f);
  const int graphicPx = (int)((float)kIconDip * scale + 0.5f);   // = 桌面图形边长 px
  return (float)LayoutEngine::ContentBlockHeightPx(graphicPx, dpi);
}

// 展开态"内容在格内的纵向偏移"（px）：把内容块在**格内**垂直居中。
//   ⚠ 为什么不是"贴顶 + 6 DIP"：那是**收起态**口径（块贴格顶、下方留给名称与桌面标签行），
//     展开态沿用它会让内容整体偏上 —— 实测终态帧上下留白 25 vs 21（mock 复算 +14px 偏差）。
//   返回 = (格高 − 内容块高) / 2；格高不足时返回 0（内容顶到格顶，不产生负偏移）。
float Renderer::ExpandedIconOffsetY(float cellH, float scale) {
  const float off = (cellH - ContentBlockHeightPx(scale)) * 0.5f;
  return (off > 0.0f) ? off : 0.0f;
}

// 展开态"内容包络到面板边的上/下留白"（px）——**判据用的量**，与绘制同源。
//   为什么单独给出来：探针要断言"四边留白相等"，而它必须与绘制**用同一个算式**，
//   否则就是"夹具自己算一遍、再与自己的算式比"（KI-102 同族：同义反复的假绿）。
//   上留白 = M + 格内偏移；下留白 = M + (格高 − 格内偏移 − 内容块高)。
float Renderer::ExpandedInsetTopPx(int marginPx, float cellH, float scale) {
  return (float)marginPx + ExpandedIconOffsetY(cellH, scale);
}
float Renderer::ExpandedInsetBottomPx(int marginPx, float cellH, float scale) {
  const float off = ExpandedIconOffsetY(cellH, scale);
  const float below = cellH - off - ContentBlockHeightPx(scale);
  return (float)marginPx + ((below > 0.0f) ? below : 0.0f);
}

// ---- D32 方形口径：条目名最多能放几行（1 = 单行末尾省略号）----
//   判据是**真实格高**：图标顶偏移（kCollapsedTopPadDip）+ 图标高 + 图标到名称的间隙（4 DIP）
//   之后剩下的高度里，能装下几个 `kNameLineDip` 行。
//   实测依据（为什么必须有这条）：
//     · 非方形口径格高 128px：剩余 ≈ 48px，两行（35px）放得下 ⇒ 返回 2，行为与改动前一致。
//     · 方形口径格高 95px：剩余 ≈ 15px，两行放不下 ⇒ 返回 1（实测两行名字会溢出 ~230 像素/格）。
//   ⚠ 上限恒为 2（D5 契约"最多 2 行"不放开）；下限 1（至少给一行，哪怕挤）。
//   ⚠ D33（2026-10-16）：格边长成为**自由排版量**（kTileStepDip，本机 85px）⇒ 垂直预算进一步收紧：
//     S=95 时剩余 22.5px（一行 17.5px 刚好）、S=85 时只剩 12.5px（**一行也放不下**）。
//     因此除"行数"外还必须给**字号/行高**留出收缩余地，否则名称会越出格底压到下一行
//     （实测 S=85 时溢出 328 个文字像素）。
int Renderer::NameLineCapacity(int cellH, int iconPx, float scale) {
  const float top = (float)LayoutEngine::kCollapsedTopPadDip * scale;   // 图标在格内的上留白
  const float gap = 4.0f * scale;                                      // 图标底 → 名称顶
  const float avail = (float)cellH - top - (float)iconPx - gap;
  const float line = (float)kNameLineDip * scale;
  if (line <= 0.0f) return 2;
  int n = (int)(avail / line);
  if (n > 2) n = 2;   // D5 上限
  if (n < 1) n = 1;   // 至少一行
  return n;
}

// ---- D33：名称的**实际可用高度**（px）与随之收缩的字号 ----
//   为什么需要：格高不够时不能只"限行数"——行数下限是 1，而一行的 17.5px 在 S=85 下也放不下。
//   本函数给出真实可用高度；调用方据此把"行高/字号"按比例压下来（保持可读、不越界）。
//   返回可用高度（px）；调用方按 min(1, avail/(行高×行数)) 缩放字号。
float Renderer::NameAvailHeightPx(int cellH, int iconPx, float scale) {
  const float top = (float)LayoutEngine::kCollapsedTopPadDip * scale;
  const float gap = 4.0f * scale;
  const float avail = (float)cellH - top - (float)iconPx - gap;
  return (avail > 0.0f) ? avail : 0.0f;
}

int Renderer::morphContainerDrawsForTest() const { return impl_ ? impl_->auditDraws : -1; }
int Renderer::emptySlotDrawsForTest() const { return impl_ ? impl_->emptySlotDraws : -1; }

// D59：上一次 RenderPass 实际采用的浮点视口（空 = 该帧没走亚像素路径）
FloatRect Renderer::viewportFForTest() const { return impl_ ? impl_->lastViewportF : FloatRect{}; }

void Renderer::AuditMorphScale(float frameScale, float contentScale, float frameAspect) {
  if (!impl_) return;
  impl_->msValid = true;
  impl_->msFrameScale = frameScale;
  impl_->msContentScale = contentScale;
  impl_->msFrameAspect = frameAspect;
}
Renderer::MorphScaleAudit Renderer::morphScaleAuditForTest() const {
  MorphScaleAudit a;
  if (!impl_) return a;
  a.valid = impl_->msValid;
  a.frameScale = impl_->msFrameScale;
  a.contentScale = impl_->msContentScale;
  a.frameAspect = impl_->msFrameAspect;
  return a;
}
void Renderer::resetMorphScaleAuditForTest() {
  if (!impl_) return;
  impl_->msValid = false;
  impl_->msFrameScale = 0.0f;
  impl_->msContentScale = 0.0f;
  impl_->msFrameAspect = 0.0f;
}
void Renderer::ResetFrameAudit() {
  if (!impl_) return;
  impl_->auditDraws = 0;
  impl_->auditRectValid = false;
  for (int i = 0; i < 6; ++i) { impl_->auditRect[i] = 0.0f; }
  for (int s = 0; s < 2; ++s) impl_->lastItem[s] = Renderer::Impl::LastItemBox{};
}

// 2026-10-31：本帧第 slot 趟画出的**第 0 个条目的图标框与名称框**（窗口坐标 px）。
//   为什么要有它：D48 原来用"全帧白色像素质心"判"文字相对图标有没有动"，
//   而玻璃的镜面环高光也是近白像素 ⇒ 量到的是"白色像素整体重心"，同一份几何也能读出
//   2.5px 的假差（实测两次改动的 dx 都落在 2.50~2.51）。改成回填绘制时**真正用的矩形**，
//   判据就从"像素统计"变成"几何等式"，不再受抗锯齿/高光干扰。
bool Renderer::lastItemBoxForTest(int slot, float* ix, float* iy, float* isz,
                                  float* nx, float* ny, float* nw, float* nh) const {
  if (!impl_ || slot < 0 || slot > 1) return false;
  const Impl::LastItemBox& b = impl_->lastItem[slot];
  if (!b.ok) return false;
  if (ix) *ix = b.ix;
  if (iy) *iy = b.iy;
  if (isz) *isz = b.isz;
  if (nx) *nx = b.nx;
  if (ny) *ny = b.ny;
  if (nw) *nw = b.nw;
  if (nh) *nh = b.nh;
  return true;
}

// D46：容器几何读回（见 Renderer.h 的 MorphContainerAudit 说明）
Renderer::MorphContainerAudit Renderer::morphContainerAuditForTest() const {
  MorphContainerAudit a{};
  if (!impl_) return a;
  a.valid = impl_->auditRectValid;
  a.l = impl_->auditRect[0]; a.t = impl_->auditRect[1];
  a.r = impl_->auditRect[2]; a.b = impl_->auditRect[3];
  a.rx = impl_->auditRect[4]; a.ry = impl_->auditRect[5];
  return a;
}

}  // namespace mf
