#include "ui/Renderer/PaintPass.h"
#include "ui/Renderer/Geometry.h"

namespace mf {
using namespace drawing;

void Renderer::PaintPass::DrawExpanded() {
  PreparePanel();
  // 图标不可用但目标仍有效时，用文档轮廓区分空格和失效条目。
  const auto drawFileGlyph = [&](float x, float y, float size, float alpha = 1.0f) {
    if (size < 8.f || alpha <= 0.005f) return;
    brush->SetColor(PaletteColor(pale.nameText, .82f * std::clamp(alpha, 0.0f, 1.0f)));
    const float stroke = std::max(1.f, size * .045f);
    rt->DrawRectangle(RectF(x + size*.25f, y + size*.16f, x + size*.75f, y + size*.84f),
                      brush.Get(), stroke);
    for (float offset : {.40f, .57f})
      rt->DrawLine(D2D1::Point2F(x + size*.35f, y + size*offset),
                   D2D1::Point2F(x + size*.65f, y + size*offset), brush.Get(), stroke);
  };
  const D2D1::Matrix3x2F curXf = (hasFill ? fillXf : D2D1::Matrix3x2F::Identity());
  // ================= 条目 =================
  // ⚠ D46：容器的**绘制调用**已下移到"内容包络算完之后"（见下方 D46 段）——
  //   否则容器先按收敛尺寸画下，就没机会被撑到"能装下内容"。
  const float iconPx = kIconDip * scale;
  const float tileDip = (float)LayoutEngine::kTileDip * scale;
  // ---- D32：条目偏移必须用**真实格子**的尺寸，不能用固定 pitch ----
  //   格距改为桌面格步后（本机 95×128），`kTileDip`（= 92 DIP 的 pitch）既不是格宽也不是格高：
  //     用它算"图标在格内居中"会横向偏 (95−115)/2 = −10px；更糟的是它**碰巧**在旧口径下等于
  //     格宽（旧格宽 == 旧 pitch == 115px），所以这个错误在改动前**看不见**（属 KI-115 同族：
  //     夹具/实现里把两个恰好相等的量当成同一个量）。
  //   ⇒ 改从 layout.cells[0] 现算格宽/格高；没有格子（空态/未上页）时回退旧 pitch。
  const float cellW = (in.layout.cellCount > 0)
                          ? (float)(in.layout.cells[0].right - in.layout.cells[0].left)
                          : tileDip;
  // 图标在格内的横向偏移：有格步时与引擎/桌面同款（StepOffsetPx，块居中于**格步**），
  //   否则回退 (格宽 − 块)/2 的旧口径。纵向仍是"贴顶 + 6 DIP"（D24 实测桌面口径）。
  //   ⚠ 这里传的是**物理像素**（cellW 与 iconPx 都已是 px）—— StepOffsetPx 的单位是 px，
  //     引擎里那张表同样用 px（LayoutInput 的 anchor/graphicPx 都是 px）。
  // ---- v9：格内图标偏移**取引擎报出的那份**（= 面板边距 M），不再自行推导 ----
  //   为什么必须读引擎的：面板边距 M 与格内偏移必须是**同一个值**（否则内容溢出面板，
  //   见 LayoutEngine::PanelMarginPx 注释）；两处各推一遍必然分叉（KI-102 同族教训）。
  //   引擎没报（老调用/未给格步）时回退旧的"格内居中"口径。
  const bool hasCellOffset = (in.layout.cellOffsetPx > 0);
  const float iconOffX = hasCellOffset ? (float)in.layout.cellOffsetPx
                                       : ((cellW - iconPx) / 2.0f);
  // ---- D36（用户：「优化缩放过程中出现的不等距问题」）----
  //   ⚠ 旧值 `iconOffY = 6 DIP`（= kCollapsedTopPadDip）是**收起态**口径：
  //     "块贴格顶、下方留给名称与桌面标签行"。展开态沿用它 ⇒ 内容整体偏上，
  //     实测终态帧上下留白 25 vs 21（mock 复算偏差 +14px）—— 正是用户看到的"四周不等距"。
  //   ⇒ 展开态改为"**内容块（图标＋间隙＋名称）在格内垂直居中**"，
  //     实现抽到 `ExpandedIconOffsetY()`（单一真源，探针与引擎都从这里取）。
  //   ⚠ 格高必须用**真实格子**的（cells[0]），不能用 cellW —— 方形口径下二者相等，
  //     但非方形口径（回退路径）下不等；用错会让"居中"变成"按宽居中"。
  const float cellH = (in.layout.cellCount > 0)
                          ? (float)(in.layout.cells[0].bottom - in.layout.cells[0].top)
                          : tileDip;
  const float iconOffY = ExpandedIconOffsetY(cellH, scale);
  // 格号和交互状态均为页内下标，只有读取条目时才加上本页偏移。
  const size_t first = (std::min)(in.pageItemOffset, in.items.size());
  const int n = (int)(in.items.size() - first);

  // ================= D46：内容包络 → 把容器撑到装得下它 =================
  // 用户：「內部和外部的速度可以调整一下，尽量让内部始终在外框里面」。
  //   实测问题（本轮，逐帧量）：形变中段**图标顶部越出玻璃框最多 10px**
  //     （p40%：容器 124x118、内容 106x100；左-6 上**+10** 右-12 下-28）。
  //   根因**不是**"容器太小"，而是**容器与内容不同心**：
  //     · 容器按 `t` 从"窗口"收敛到"收起态的块∪标签"，其**中心**由那两端的中心插值决定；
  //     · 内容每帧由 MA(收起包围盒→窗口) 与 MB(面板→窗口) 两张映射各自定位后插值，
  //       其**中心**是另一条轨迹。
  //     两条轨迹不重合 ⇒ 即使容器"面积够大"，内容仍会从某一侧探出去。
  //   ⇒ 唯一有保证的做法：**先把内容包络算出来，再把容器撑到包含它**（只扩不缩）。
  //     这样两端点不受影响（端点上内容本来就在容器内），中途则恒有 内容 ⊆ 容器。
  //
  //   ⚠ 几何**只有这一处实现**（`itemBoxAt`）：容器包络与下面的绘制循环共用它 ——
  //     两处各写一遍必然分叉（KI-102 同族，本项目已多次踩过）。
  struct Map { float s, ox, oy; };
  auto mkMap = [&](const RECT& src) -> Map {
    const D2D1_RECT_F f = ToLocal(src, origin);
    const float fw = f.right - f.left, fh = f.bottom - f.top;
    // ⚠ D59：映射目标 = **浮点视口**（vw×vh，左上角 vl/vt）—— 与 fillXf 同一口径，
    //   否则"容器按小数铺、内容按整数铺"⇒ 内容相对容器轻微错位（且后段仍是台阶）。
    const float fx = (fw > 0.0f) ? (vw / fw) : 1.0f;
    const float fy = (fh > 0.0f) ? (vh / fh) : 1.0f;
    const float s = (fx < fy) ? fx : fy;
    Map m;
    m.s = s;
    m.ox = (vw - fw * s) * 0.5f + vl - f.left * s;
    m.oy = (vh - fh * s) * 0.5f + vt - f.top * s;
    return m;
  };
  //   ⚠ D53b：`morphT < 0`（收起端过冲）也算"在形变路径上"——判据若只写 `morphT > 0`，
  //     这些帧会掉进下面的恒等兜底分支（MA/MB = 恒等 ⇒ 内容按原始 layout 坐标画），
  //     实测表现为"收起动画后半段画出被裁的面板内容"（用户上报）。
  // ---- D67（2026-10-23）：与容器同一个缺口 —— `morphT` 恰好落在 0 的帧必须仍算"形变中" ----
  //   实测（收起末 2~3 帧）：`hasFill=1 morphT=0` ⇒ 旧判据 false ⇒ 走**常规面板条目循环**，
  //   把 9 个面板格按面板坐标画进 95px 的窗口（被窗口裁成"九宫格塞满方块"），
  //   且材质换成"无背板白玻璃"⇒ 观感是"最后一下突然变方、变白"。
  //   判据改为：**只要窗口还在生长（hasFill），本趟就是形变单趟**。
  const bool morphHere = hasFill || in.morphT > 0.0 || IsCollapseOvershoot(in);
  // ---- D53：mt 允许**大于 1**（形变外推 = 过冲），只夹下界与一个防御上界 ----
  //   ⚠ 旧写法 `clamp(mt, 0, 1)` 让 p>1 时内容停在终点位置、而窗口已按 p 长大
  //     ⇒ "外框在动、内部不动"（正是用户抱怨的"内部没有跟外框一起"的反面）。
  //   ⚠ 收起方向的过冲表现为 mt = 1−p < 0 ⇒ 仍夹到 0（内容停在收起端，
  //     窗口/容器继续"呼吸"），这与 D43 的收敛语义一致。
  const double mtRaw = in.morphT;
  const double mt = morphHere ? ((mtRaw < 0.0) ? 0.0 : ((mtRaw > 1.5) ? 1.5 : mtRaw)) : 0.0;
  // 单趟形变的两张端点映射（起点：收起包围盒 → 窗口；终点：面板 → 窗口）
  const Map MA = morphHere ? mkMap(in.morphBlockRect) : Map{1.0f, 0.0f, 0.0f};
  const Map MB = morphHere ? mkMap(in.layout.panel) : Map{1.0f, 0.0f, 0.0f};
  const RECT cIcon = in.layout.collapsedIconRect;
  const float tileW = (float)(cIcon.right - cIcon.left);
  const float tileH = (float)(cIcon.bottom - cIcon.top);
  const float micro = tileW / 4.0f, mgap = tileW / 24.0f, mpad = tileW / 12.0f;
  const float mSpan = 3.0f * micro + 2.0f * mgap;
  const int cnt = (in.layout.itemsOnPage > 0) ? in.layout.itemsOnPage : 9;
  const int pageDrawCount = (std::min)({cnt, n, kMaxCellsPerPage});
  const int gridCols = (in.layout.gridUsed.cols > 0) ? in.layout.gridUsed.cols : 3;
  // 首页且 3 列时（3×1/3×2/3×3/3×4 等），收起 3×3 微预览与展开网格列拓扑一致，可做 1:1 径向形变；
  // 非 3 列（4×4/4×3/5×4/2×2 等）或从第 2 页起收起时，改用“收起 3×3 淡出 ↔ 真实网格整体等比缩放淡入”，
  // 彻底避免跨行斜飞穿插与页末硬切。
  const bool sameGridTopology = (gridCols == 3) && (first == 0);
  const bool hasOverflowBadge = (in.items.size() > 9);
  // 条目 i 在形变期 t 的**图标方框**（窗口坐标，仅用于 sameGridTopology 模式）。
  // 第 10 项起（3×4/3×5 等第 4 行起）锚定在收起 3×3 底行同列，沿纵轴自然滑出而非跨行穿插。
  auto itemBoxAt = [&](int i, float* x, float* y, float* sz) {
    const int col = i % 3;
    const int row = (i < 9) ? (i / 3) : 2;
    const float alx = (float)(cIcon.left - origin.left) + mpad + col * (micro + mgap);
    const float aly = (float)(cIcon.top - origin.top) + (tileH - mSpan) * 0.5f +
                      row * (micro + mgap);
    const float apx = MA.s * alx + MA.ox, apy = MA.s * aly + MA.oy;
    const float asz = micro * MA.s;
    const RECT cell = in.layout.cells[i];
    const float blx = (float)(cell.left - origin.left) + iconOffX;
    const float bly = (float)(cell.top - origin.top) + iconOffY;
    const float bpx = MB.s * blx + MB.ox, bpy = MB.s * bly + MB.oy;
    const float bsz = iconPx * MB.s;
    *x = apx + (bpx - apx) * (float)mt;
    *y = apy + (bpy - apy) * (float)mt;
    *sz = asz + (bsz - asz) * (float)mt;
  };
  // 条目 i 在形变期 t 的**名称方框**（窗口坐标）。与绘制循环共用（单一实现）。
  //   ⚠ 名称也是"内部"，必须一起进容器包络（否则可能探出容器 —— 见 D48）。
  //
  // ---- 2026-10-31 修订（用户两次上报「文字偏移」）----
  //   **修前有两处独立的错**，必须一起改，否则怎么看都"没修"：
  //     ① 静止态名称按**格子**居中（`cellX + 4·scale`，nameW = cellW − 8·scale）
  //        ⇒ 而图标在格内并不居中（横向偏移 = `iconOffX = cellOffsetPx` = 面板边距 M，
  //        它是由**内容块高**推出的纵向居中量）⇒ 名称中心比图标中心**偏左 2.5px**（120dpi）。
  //        这是"平时看着就没对准图标"的那一半 —— 上一轮只动了动画，所以用户说"还没修"。
  //     ② 形变期把名称在"迷你图标中心"与"格中心"之间按 mt 插值
  //        ⇒ 起亮（t≈0.55）之后还会再滑 1.1px → 0.5px。这是"过渡期间在动"的那一半。
  //
  //   ⇒ 现在统一为**一条**几何：名称块的水平中心 == 当前图标框的中心、顶 == 图标底 + 4 DIP。
  //     静止态与形变态用同一个映射（图标框），端点自然重合（D48 的契约不受影响）。
  //     这样图标与名称永远是"一个整体"——图标缩放/平移时名称跟着走，不会相对滑动。
  //
  //   ⚠ 这里**不再引用** `cells[i].left + 4·scale`：那条式子只在"名称按格居中"的口径下成立。
  auto nameBoxAt = [&](int i, float* x, float* y, float* bw, float* bh) {
    const float nameW = cellW - 8.0f * scale;
    const float nameLines = (float)NameLineCapacity((int)cellW, (int)iconPx, scale);
    const float avail = NameAvailHeightPx((int)cellW, (int)iconPx, scale);
    const float need = kNameLineDip * nameLines * scale;
    float shrink = (avail > 0.0f && need > 0.0f) ? (avail / need) : 1.0f;
    if (shrink > 1.0f) shrink = 1.0f;
    if (shrink < 0.55f) shrink = 0.55f;
    float ix = 0.0f, iy = 0.0f, isz = 0.0f;
    itemBoxAt(i, &ix, &iy, &isz);
    *x = ix + isz * 0.5f - nameW * 0.5f;
    *y = iy + isz + 4.0f * scale;
    *bw = nameW;
    *bh = kNameLineDip * nameLines * scale * shrink;
  };
  // 只有**收敛帧**需要撑（未收敛时容器 = 面板铺满窗口，内容按面板映射落在其中，不可能越出）
  if (morphHere && containerConverged && n > 0) {
    if (sameGridTopology && pageDrawCount > 0) {
      float eL = 0.0f, eT = 0.0f, eR = 0.0f, eB = 0.0f;
      // ---- D65（2026-10-22）：名称进包络必须**连续**，不许用 alpha 阈值一刀切 ----
      const float nameK = NameAlphaFor(mt);
      const int baseCount = (std::min)(pageDrawCount, 9);
      for (int i = 0; i < baseCount; ++i) {
        float x = 0.0f, y = 0.0f, sz = 0.0f;
        itemBoxAt(i, &x, &y, &sz);
        if (i == 0) { eL = x; eT = y; eR = x + sz; eB = y + sz; }
        else {
          if (x < eL) eL = x;
          if (y < eT) eT = y;
          if (x + sz > eR) eR = x + sz;
          if (y + sz > eB) eB = y + sz;
        }
        if (nameK > 0.001f) {
          float nx = 0.0f, ny = 0.0f, nw = 0.0f, nh = 0.0f;
          nameBoxAt(i, &nx, &ny, &nw, &nh);
          // 从"图标框"连续长成"名称框"：k=0 ⇒ 与图标框重合（不改包络）
          const float nL2 = x + (nx - x) * nameK;
          const float nT2 = y + (ny - y) * nameK;
          const float nR2 = (x + sz) + ((nx + nw) - (x + sz)) * nameK;
          const float nB2 = (y + sz) + ((ny + nh) - (y + sz)) * nameK;
          if (nL2 < eL) eL = nL2;
          if (nT2 < eT) eT = nT2;
          if (nR2 > eR) eR = nR2;
          if (nB2 > eB) eB = nB2;
        }
      }
      // 3×4 / 3×5 等超 9 项网格：按 extraK 连续权重并入第 10 项起包络，兼顾 D46 与 D65。
      if (pageDrawCount > 9) {
        const float extraK = SmoothStep(0.08f, 0.40f, (float)mt);
        if (extraK > 0.001f) {
          const float baseL = eL, baseT = eT, baseR = eR, baseB = eB;
          for (int i = 9; i < pageDrawCount; ++i) {
            float x = 0.0f, y = 0.0f, sz = 0.0f;
            itemBoxAt(i, &x, &y, &sz);
            const float xL = baseL + (x - baseL) * extraK;
            const float xT = baseT + (y - baseT) * extraK;
            const float xR = baseR + ((x + sz) - baseR) * extraK;
            const float xB = baseB + ((y + sz) - baseB) * extraK;
            if (xL < eL) eL = xL;
            if (xT < eT) eT = xT;
            if (xR > eR) eR = xR;
            if (xB > eB) eB = xB;
            const float extraNameK = nameK * extraK;
            if (extraNameK > 0.001f) {
              float nx = 0.0f, ny = 0.0f, nw = 0.0f, nh = 0.0f;
              nameBoxAt(i, &nx, &ny, &nw, &nh);
              const float nL2 = baseL + (nx - baseL) * extraNameK;
              const float nT2 = baseT + (ny - baseT) * extraNameK;
              const float nR2 = baseR + ((nx + nw) - baseR) * extraNameK;
              const float nB2 = baseB + ((ny + nh) - baseB) * extraNameK;
              if (nL2 < eL) eL = nL2;
              if (nT2 < eT) eT = nT2;
              if (nR2 > eR) eR = nR2;
              if (nB2 > eB) eB = nB2;
            }
          }
        }
      }
      // 只扩不缩：容器原本更大时保持原样（端点保真不受影响）
      if (eL < containerRect.left) containerRect.left = eL;
      if (eT < containerRect.top) containerRect.top = eT;
      if (eR > containerRect.right) containerRect.right = eR;
      if (eB > containerRect.bottom) containerRect.bottom = eB;
    }
    // ---- D50：容器**必须夹回视口**（否则左侧/上侧圆角被窗口裁掉 ⇒ 用户看到的"像被裁了一样"）----
    if (containerRect.left < vl) containerRect.left = vl;
    if (containerRect.top < vt) containerRect.top = vt;
    if (containerRect.right > vl + vw) containerRect.right = vl + vw;
    if (containerRect.bottom > vt + vh) containerRect.bottom = vt + vh;
  }

  // ================= 面板容器 =================
  // D43：容器收敛时用 **Identity + 已收敛的窗口坐标矩形**画（否则会被 fillXf 重新拉满）
  DrawPanelContainer(containerConverged ? D2D1::Matrix3x2F::Identity() : curXf);
  const D2D1_RECT_F activeContainer =
      containerConverged ? containerRect : RectF(vl, vt, vl + vw, vt + vh);
  // 内容（条目）改用 contentXf：Fill 时与上面相同；Contain/Cover 时是等比+居中（KI-128）
  rt->SetTransform(hasFill ? contentXf : curXf);

  // 玻璃、阴影和分页圆点固定。只绘制视口内至多两页的条目。
  const bool resizeHere = !morphHere && in.resizeAnim && in.viewportF.valid();
  const int capacity = in.layout.perPage;
  const bool sliding = !morphHere && !resizeHere && in.pagePosition >= 0.0 && in.layout.pageCount > 1 &&
                       capacity > 0 && capacity <= kMaxCellsPerPage;
  const double position = sliding
      ? std::clamp(in.pagePosition, 0.0, double(in.layout.pageCount - 1)) : double(in.layout.page);
  const int leftPage = (int)position;
  const RECT panel = in.layout.panel;
  const int stride = panel.right - panel.left;
  const int shift = (int)std::lround((position - leftPage) * stride);
  if (sliding) {
    const float inset = 4.0f * scale;
    rt->PushAxisAlignedClip(RectF(panel.left - origin.left + inset, panel.top - origin.top + inset,
                                  panel.right - origin.left - inset, panel.bottom - origin.top - inset),
                            D2D1_ANTIALIAS_MODE_ALIASED);
  } else if (resizeHere) {
    // 网格切换平滑动画：先按动画玻璃容器裁剪，再把终态网格内容居中微缩落位到当前容器
    const float inset = 4.0f * scale;
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->PushAxisAlignedClip(RectF(vl + inset, vt + inset, vl + vw - inset, vt + vh - inset),
                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const double rp = std::clamp(in.resizeProgress, 0.0, 1.0);
    const float smooth = (float)(rp * rp * (3.0 - 2.0 * rp));
    const float settleScale = 0.94f + 0.06f * smooth;
    // 条目图标/文字以 (cell - origin) 绘制（不含 +vl/+vt），故绘制中心不能再叠加 vl/vt
    const float drawnCx = (float)(panel.left + panel.right) * 0.5f - (float)origin.left;
    const float drawnCy = (float)(panel.top + panel.bottom) * 0.5f - (float)origin.top;
    const float vpCx = vl + vw * 0.5f;
    const float vpCy = vt + vh * 0.5f;
    const D2D1::Matrix3x2F resizeXf =
        D2D1::Matrix3x2F::Translation(vpCx - drawnCx, vpCy - drawnCy) *
        D2D1::Matrix3x2F::Scale(settleScale, settleScale, D2D1::Point2F(vpCx, vpCy));
    rt->SetTransform(resizeXf);
  }

  // ---- KI-128 B：形变期走"单一内容趟"（下面的常规条目循环被跳过）----
  // 逐条目把图标矩形从"微预览位"插值到"面板格位"，并让条目名在后段淡入。
  //   坐标系：直接以**窗口坐标**作图（SetTransform(Identity)），两端点各自先经
  //   "等比 contain"映射到窗口 —— 与 KI-128 的 Contain 同一策略，故全程无形变。
  if (morphHere) {   // morphT>0 = 本趟确实是"形变单趟"（见 Renderer.h）
    const double t = mt;
    const float nameAlpha = NameAlphaFor((double)t);
    const D2D1_RECT_F pf = ToLocal(in.layout.panel, origin);
    const float panelW = pf.right - pf.left;
    const float panelH = pf.bottom - pf.top;
    const float frameScale = (panelW > 0.0f) ? (vw / panelW) : 0.0f;
    const float frameAspect = (vh > 0.0f) ? (vw / vh) : 0.0f;
    const int mNameLines = NameLineCapacity((int)cellW, (int)iconPx, scale);
    const float mNameW = cellW - 8.0f * scale;
    const float mNameAvail = NameAvailHeightPx((int)cellW, (int)iconPx, scale);
    const float mNameNeed = kNameLineDip * (float)mNameLines * scale;
    float mNameShrink = (mNameAvail > 0.0f && mNameNeed > 0.0f) ? (mNameAvail / mNameNeed) : 1.0f;
    if (mNameShrink > 1.0f) mNameShrink = 1.0f;
    if (mNameShrink < 0.55f) mNameShrink = 0.55f;
    const float mNameH = kNameLineDip * (float)mNameLines * scale * mNameShrink;

    if (sameGridTopology) {
      owner.AuditMorphScale(frameScale, MB.s, frameAspect);
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      (void)tileH;
      (void)mSpan;
      const float normBlend = 1.0f - std::clamp((float)t, 0.0f, 1.0f);
      const float badgeAlpha =
          hasOverflowBadge ? (1.0f - SmoothStep(0.02f, 0.30f, (float)t)) : 0.0f;
      const float icon8Alpha = hasOverflowBadge ? SmoothStep(0.08f, 0.38f, (float)t) : 1.0f;
      const float extraAlpha = SmoothStep(0.08f, 0.40f, (float)t);
      const auto drawMorphItem = [&](int i, float itemA, float itemNormBlend) {
        if (itemA <= 0.01f) return;
        float x = 0.0f, y = 0.0f, sz = 0.0f;
        itemBoxAt(i, &x, &y, &sz);
        const RenderItem& it = in.items[first + (size_t)i];
        if (ComPtr<ID2D1Bitmap> bmp = GetIcon(it.iconPng)) {
          D2D1_RECT_F srcRect{};
          const bool useSrc =
              ComputeNormalizedIconSrcRect(it.iconPng, bmp.Get(), itemNormBlend, &srcRect);
          const float bmpOpacity = itemA * (it.missing ? 0.42f : 1.0f);
          if (useSrc) {
            rt->DrawBitmap(bmp.Get(), RectF(x, y, x + sz, y + sz), bmpOpacity,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRect);
          } else {
            rt->DrawBitmap(bmp.Get(), RectF(x, y, x + sz, y + sz), bmpOpacity,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
          }
        } else {
          brush->SetColor(PaletteColor(pale.iconFallback, pale.iconFallback.a * itemA));
          rt->FillRoundedRectangle(
              D2D1::RoundedRect(RectF(x, y, x + sz, y + sz), sz * 0.18f, sz * 0.18f), brush.Get());
          if (!it.missing) drawFileGlyph(x, y, sz, itemA);
        }
        if (it.running && !it.missing) {
          const float rdot = 2.0f * scale;
          brush->SetColor(PaletteColor(pale.runningDot, pale.runningDot.a * itemA));
          rt->FillEllipse(
              D2D1::Ellipse(D2D1::Point2F(x + sz / 2.0f, y + sz + 2.0f * scale), rdot, rdot),
              brush.Get());
        }
        const float itemNameAlpha = nameAlpha * itemA;
        if (itemNameAlpha > 0.01f && !it.name.empty()) {
          float nameX = 0.0f, nameTop = 0.0f, nameW = 0.0f, nameH = 0.0f;
          nameBoxAt(i, &nameX, &nameTop, &nameW, &nameH);
          if (i == 0) {
            auto& b = owner.impl_->lastItem[0];
            b.ok = true; b.ix = x; b.iy = y; b.isz = sz;
            b.nx = nameX; b.ny = nameTop; b.nw = nameW; b.nh = nameH;
          }
          IDWriteTextLayout* lay =
              owner.CachedNameLayout(it.name, 0, nameW, nameH, kNameLineDip * scale * mNameShrink);
          if (lay) {
            DrawContentText(lay, nameX, nameTop, pale.nameText,
                            itemNameAlpha * (it.missing ? 0.60f : 1.0f));
          }
        }
      };

      const int baseCount = (std::min)(pageDrawCount, 9);
      for (int i = 0; i < baseCount; ++i) {
        if (i == 8 && hasOverflowBadge) {
          float bx = 0.0f, by = 0.0f, bsz = 0.0f;
          itemBoxAt(8, &bx, &by, &bsz);
          if (badgeAlpha > 0.01f) {
            DrawOverflowBadge(bx + bsz * 0.5f, by + bsz * 0.5f, bsz, badgeAlpha);
          }
          drawMorphItem(8, icon8Alpha, 0.0f);
        } else {
          drawMorphItem(i, 1.0f, normBlend);
        }
      }
      if (pageDrawCount > 9 && extraAlpha > 0.01f) {
        rt->PushAxisAlignedClip(activeContainer, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (int i = 9; i < pageDrawCount; ++i) {
          drawMorphItem(i, extraAlpha, 0.0f);
        }
        rt->PopAxisAlignedClip();
      }
    } else {
      // 非 3 列网格或非首页收起：收起 3×3 微预览与展开真实网格在玻璃容器内原地等比缩放交接，
      // 不按 3 列索引重排，且全页（含第 10 项起与过冲帧）同步平滑淡入。
      const float cW = activeContainer.right - activeContainer.left;
      const float cH = activeContainer.bottom - activeContainer.top;
      const float vpCx = (activeContainer.left + activeContainer.right) * 0.5f;
      const float vpCy = (activeContainer.top + activeContainer.bottom) * 0.5f;
      const float gridScale =
          (panelW > 0.0f && panelH > 0.0f) ? (std::min)(cW / panelW, cH / panelH) : 1.0f;
      owner.AuditMorphScale(frameScale, gridScale, frameAspect);
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      rt->PushAxisAlignedClip(activeContainer, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

      const float previewAlpha = 1.0f - SmoothStep(0.02f, 0.30f, (float)t);
      if (previewAlpha > 0.01f && tileW > 0.0f && tileH > 0.0f) {
        const float sPrev = (std::min)(cW / tileW, cH / tileH);
        const float cDrawnCx = (float)(cIcon.left + cIcon.right) * 0.5f - (float)origin.left;
        const float cDrawnCy = (float)(cIcon.top + cIcon.bottom) * 0.5f - (float)origin.top;
        const D2D1::Matrix3x2F previewXf =
            D2D1::Matrix3x2F::Translation(vpCx - cDrawnCx, vpCy - cDrawnCy) *
            D2D1::Matrix3x2F::Scale(sPrev, sPrev, D2D1::Point2F(vpCx, vpCy));
        rt->SetTransform(previewXf);
        DrawCollapsedPreviewContent(cIcon, previewAlpha, false);
      }

      const float expandedAlpha = SmoothStep(0.08f, 0.38f, (float)t);
      if (expandedAlpha > 0.01f && pageDrawCount > 0 && panelW > 0.0f && panelH > 0.0f) {
        const float drawnCx = (float)(panel.left + panel.right) * 0.5f - (float)origin.left;
        const float drawnCy = (float)(panel.top + panel.bottom) * 0.5f - (float)origin.top;
        const D2D1::Matrix3x2F gridXf =
            D2D1::Matrix3x2F::Translation(vpCx - drawnCx, vpCy - drawnCy) *
            D2D1::Matrix3x2F::Scale(gridScale, gridScale, D2D1::Point2F(vpCx, vpCy));
        rt->SetTransform(gridXf);
        for (int i = 0; i < pageDrawCount; ++i) {
          const RECT cell = in.layout.cells[i];
          const float ix = (float)(cell.left - origin.left) + iconOffX;
          const float iy = (float)(cell.top - origin.top) + iconOffY;
          const RenderItem& it = in.items[first + (size_t)i];
          if (ComPtr<ID2D1Bitmap> bmp = GetIcon(it.iconPng)) {
            rt->DrawBitmap(bmp.Get(), RectF(ix, iy, ix + iconPx, iy + iconPx),
                           expandedAlpha * (it.missing ? 0.42f : 1.0f),
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
          } else {
            const D2D1_ROUNDED_RECT fallbackRR = D2D1::RoundedRect(
                RectF(ix, iy, ix + iconPx, iy + iconPx), kIconRadiusDip * scale,
                kIconRadiusDip * scale);
            brush->SetColor(PaletteColor(pale.iconFallback, pale.iconFallback.a * expandedAlpha));
            rt->FillRoundedRectangle(fallbackRR, brush.Get());
            if (!it.missing) drawFileGlyph(ix, iy, iconPx, expandedAlpha);
          }
          if (it.running && !it.missing) {
            const float rdot = 2.0f * scale;
            brush->SetColor(PaletteColor(pale.runningDot, pale.runningDot.a * expandedAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ix + iconPx / 2.0f,
                                                        iy + iconPx + 1.5f * scale),
                                          rdot, rdot),
                            brush.Get());
          }
          if (it.missing) {
            const float br = 7.5f * scale;
            const float bx = ix + iconPx - br;
            const float by = iy + br;
            brush->SetColor(Rgba(0xFF, 0xB0, 0x20, expandedAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), br, br), brush.Get());
            brush->SetColor(Rgba(0x20, 0x14, 0x00, expandedAlpha));
            const wchar_t* bang = L"!";
            rt->DrawText(bang, 1, owner.impl_->badgeFormat.Get(),
                         RectF(bx - br, by - br + 1.0f * scale, bx + br, by + br + 1.0f * scale),
                         brush.Get());
          }
          const float itemNameAlpha = nameAlpha * expandedAlpha;
          if (itemNameAlpha > 0.01f && !it.name.empty()) {
            const float nameX = ix + (iconPx - mNameW) * 0.5f;
            const float nameTop = iy + iconPx + 4.0f * scale;
            if (i == 0) {
              auto& b = owner.impl_->lastItem[0];
              b.ok = true;
              b.ix = ix * gridXf._11 + gridXf._31;
              b.iy = iy * gridXf._22 + gridXf._32;
              b.isz = iconPx * gridScale;
              b.nx = nameX * gridXf._11 + gridXf._31;
              b.ny = nameTop * gridXf._22 + gridXf._32;
              b.nw = mNameW * gridScale;
              b.nh = mNameH * gridScale;
            }
            IDWriteTextLayout* lay = owner.CachedNameLayout(
                it.name, 0, mNameW, mNameH, kNameLineDip * scale * mNameShrink);
            if (lay) {
              DrawContentText(lay, nameX, nameTop, pale.nameText,
                              itemNameAlpha * (it.missing ? 0.60f : 1.0f));
            }
          }
        }
      }
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      rt->PopAxisAlignedClip();
    }
    // 多页分页圆点在形变末段（t ∈ (0.72, 1.0]）随容器平滑淡入/淡出，避免收起首帧圆点突然闪消。
    if (in.layout.dotsVisible && in.layout.dotCount > 1 && t > 0.72 && panelW > 0.0f && panelH > 0.0f) {
      const float dotFade = SmoothStep(0.72f, 1.0f, (float)t);
      const float dotRise = (1.0f - dotFade) * 3.0f * scale;
      const float cW2 = activeContainer.right - activeContainer.left;
      const float cH2 = activeContainer.bottom - activeContainer.top;
      const float vpCx2 = (activeContainer.left + activeContainer.right) * 0.5f;
      const float vpCy2 = (activeContainer.top + activeContainer.bottom) * 0.5f;
      const float dScale = (std::min)(cW2 / panelW, cH2 / panelH);
      const float drawnCx2 = (float)(panel.left + panel.right) * 0.5f - (float)origin.left;
      const float drawnCy2 = (float)(panel.top + panel.bottom) * 0.5f - (float)origin.top;
      const D2D1::Matrix3x2F dotXf =
          D2D1::Matrix3x2F::Translation(vpCx2 - drawnCx2, vpCy2 - drawnCy2) *
          D2D1::Matrix3x2F::Scale(dScale, dScale, D2D1::Point2F(vpCx2, vpCy2));
      rt->SetTransform(dotXf);
      const float r0 = (float)in.layout.dotRadiusDip * scale;
      for (int di = 0; di < in.layout.dotCount && di < 20; ++di) {
        const float weight = (float)(std::max)(0.0, 1.0 - std::fabs(position - di));
        const float r = r0 * (1.0f + float(LayoutEngine::kActiveDotScale - 1.0) * weight);
        const float cx = (float)(in.layout.dotCenters[di].x - origin.left);
        const float cy = (float)(in.layout.dotCenters[di].y - origin.top) + dotRise;
        const auto& a = pale.dotInactive;
        const auto& b = pale.dotActive;
        const float alpha = (a.a + (b.a - a.a) * weight) * dotFade;
        brush->SetColor(D2D1::ColorF(a.r + (b.r - a.r) * weight, a.g + (b.g - a.g) * weight,
                                     a.b + (b.b - a.b) * weight, alpha));
        const float rxDot = r * (1.0f + 0.30f * weight);
        if (weight > 0.05f) {
          const D2D1_ROUNDED_RECT pill =
              D2D1::RoundedRect(RectF(cx - rxDot, cy - r, cx + rxDot, cy + r), r, r);
          rt->FillRoundedRectangle(pill, brush.Get());
        } else {
          rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush.Get());
        }
      }
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
    }
    // ---- D43：收起端补画**块下方标签**，让形变终点 == 静态收起态 ----
    //   实测差异（p057 vs 收起态）：图标带**已逐值相同**（49x45，列带/行带全同），
    //   唯二差的两项是 ① 容器足迹（上面已按 t 收敛）② 标签（白字 2 vs 125 像素）。
    //   本段补 ②；几何取 collapsedLabelRect（与静态路径同源，不另算）。
    //   ⚠ 不在这段改图标 —— 上一轮误判"图标没收敛"去改它，结果越改越偏。
    {
      const float la = LabelAlphaFor((double)t);
      const RECT& lr = in.layout.collapsedLabelRect;
      if (la > 0.01f && lr.right > lr.left && !in.label.empty()) {
        // 容器已在画布坐标系中，直接沿用静态标签相对块中心和底边的偏移。
        const float lx = containerConverged
            ? (containerRect.left + containerRect.right) * 0.5f +
                  (float)(lr.left - (cIcon.left + cIcon.right) / 2)
            : (float)(lr.left - origin.left);
        const float ly = containerConverged
            ? containerRect.bottom + (float)(lr.top - cIcon.bottom)
            : (float)(lr.top - origin.top);
        const float lw = (float)(lr.right - lr.left);
        const float lh = (float)(lr.bottom - lr.top);
        // ---- B7c 热点②：收起态标签同样走缓存（kind=1，无行距覆盖 ⇒ spacing=0）----
        // 借用缓存里的 layout（不接管所有权，理由同上）
        IDWriteTextLayout* ll = owner.CachedNameLayout(in.label, 1, lw, lh, 0.0f);
        if (ll) {
          // 柔和下坠阴影 + 极淡四周柔晕 + 白字（与静态收起态一致，浅壁纸不生硬发黑）
          const float o = 0.65f * scale;
          brush->SetColor(Rgba(0, 0, 0, 0.24f * la));
          rt->DrawTextLayout(D2D1::Point2F(lx - o, ly), ll, brush.Get());
          rt->DrawTextLayout(D2D1::Point2F(lx + o, ly), ll, brush.Get());
          brush->SetColor(Rgba(0, 0, 0, 0.56f * la));
          rt->DrawTextLayout(D2D1::Point2F(lx, ly + 1.0f * scale), ll, brush.Get());
          brush->SetColor(Rgba(255, 255, 255, la));
          rt->DrawTextLayout(D2D1::Point2F(lx, ly), ll, brush.Get());
        }
      }
    }
  } else
  for (int slot = 0; slot < (sliding ? 2 * capacity : in.layout.itemsOnPage); ++slot) {
    const int i = sliding ? slot % capacity : slot;
    const size_t idx = (sliding ? (size_t)leftPage * capacity : first) + slot;
    if (idx >= in.items.size()) break;
    const int dx = sliding ? (slot >= capacity ? stride : 0) - shift : 0;
    const RECT cell = in.layout.cells[i];
    if (sliding && (cell.right + dx <= panel.left || cell.left + dx >= panel.right)) continue;
    const float cellX = (float)(cell.left - origin.left + dx);
    const float cellY = (float)(cell.top - origin.top);

    // ---- B7b-2 / 2026-12-29：苹果原生悬停渐入 + 按压微缩与弹簧回弹 ----
    const bool cellInteractive = (!sliding || idx == first + i);
    const bool isPressed = cellInteractive && (i == in.pressIndex);
    const bool isHovered = cellInteractive && (i == in.hoverIndex);
    const float clampedScale = std::clamp(in.pressScale, 0.90f, 1.04f);
    const bool applyPressScale =
        cellInteractive && (isPressed || i == in.pressAnimIndex) &&
        std::fabs(clampedScale - 1.0f) > 0.001f;
    const D2D1_RECT_F cellBox = RectF(cellX + vl, cellY + vt,
                                      cellX + vl + (cell.right - cell.left),
                                      cellY + vt + (cell.bottom - cell.top));
    D2D1::Matrix3x2F savedCellXf{};
    if (applyPressScale) {
      rt->GetTransform(&savedCellXf);
      rt->PushAxisAlignedClip(cellBox, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
      const D2D1_POINT_2F center = D2D1::Point2F(
          (cellBox.left + cellBox.right) * 0.5f, (cellBox.top + cellBox.bottom) * 0.5f);
      rt->SetTransform(D2D1::Matrix3x2F::Scale(clampedScale, clampedScale, center) * savedCellXf);
    }

    if (isPressed || isHovered) {
      const float ha = isPressed ? 1.0f : std::clamp(in.hoverAlpha, 0.0f, 1.0f);
      if (ha > 0.005f) {
        const theme::Rgba& fill = isPressed ? pale.pressFill : pale.hoverFill;
        const float rTile = (float)kTileRadiusDip * scale;
        const D2D1_RECT_F pillR = RectF(cellBox.left + 0.5f, cellBox.top + 0.5f,
                                        cellBox.right - 0.5f, cellBox.bottom - 0.5f);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(pillR, rTile, rTile);
        brush->SetColor(PaletteColor(fill, fill.a * ha));
        rt->FillRoundedRectangle(rr, brush.Get());
        // 顶部柔和微光泽 + 细亮描边（按压时柔和收敛，不再突兀撤边）
        const float rimMul = isPressed ? 0.45f : ha;
        brush->SetColor(PaletteColor(pale.hoverRim, pale.hoverRim.a * rimMul));
        rt->DrawRoundedRectangle(rr, brush.Get(), 1.0f);
      }
    }

    const RenderItem& it = in.items[idx];
    const float ix = cellX + iconOffX;
    const float iy = cellY + iconOffY;
    const bool isDragSourceCell = !sliding && in.internalDrag.active && (i == in.internalDrag.sourceCell);
    const float opacity = (it.missing ? 0.42f : 1.0f) * (isDragSourceCell ? 0.32f : 1.0f);
    const D2D1_ROUNDED_RECT iconRR = D2D1::RoundedRect(
        RectF(ix, iy, ix + iconPx, iy + iconPx), kIconRadiusDip * scale, kIconRadiusDip * scale);

    // 图标：圆角裁剪（12）+ 1px 内描边；失效条目整体降透明度
    // ⚠ 插值只能用 D2D1_BITMAP_INTERPOLATION_MODE_{NEAREST_NEIGHBOR,LINEAR} ——
    //   `HIGH_QUALITY_CUBIC` 属于 1.1 的 `D2D1_INTERPOLATION_MODE`，只在 ID2D1DeviceContext 上可用
    //   （实测编译失败 C2065 后，直接读 SDK 头 d2d1.h:238-244 确认；本渲染器用的是基础 RenderTarget）
    ComPtr<ID2D1Bitmap> bmp = GetIcon(it.iconPng);

    if (bmp) {
      // ⚠⚠ 实测（2026-10-13，视觉回验抓出）：**不要用 PushLayer(geometricMask) 做图标圆角裁剪**。
      //   本渲染器（WIC 位图目标的 ID2D1RenderTarget）上，加了这一层之后 `DrawBitmap`
      //   **零输出**：渲染图里只剩 1px 描边，框内像素与面板底色逐值相同。
      //   证据链：①`--test-render` 的像素断言当时**看不见**这个问题（"颜色数=48" 是被描边
      //   抗锯齿喂饱的，弱断言）；②扫描线实测：cell0 图标框内 x∈[42,82] 与面板背景同值；
      //   ③同一次渲染的**收起态微预览**（同一个 GetIcon、**没有 PushLayer**）9 个图标全部正常
      //   —— 单变量对照，确定是层而不是位图。
      //   修法：直接 DrawBitmap，用它的 **opacity 参数**表达失效条目的 .42 淡出（无需层）；
      //   圆角观感由图标自身的 alpha 形状 + 1px 圆角描边承担。
      //   若 B7b 真需要硬裁剪（例如把方形缩略图裁成圆角），改用 ID2D1DeviceContext 的
      //   `CreateRoundedRectangleGeometry` + `PushLayer` 之前，**必须先写一个最小对照实验**。
      rt->DrawBitmap(bmp.Get(), RectF(ix, iy, ix + iconPx, iy + iconPx), opacity,
                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
      // ---- D47（2026-10-16 用户：「展开后可以不用显示每格的小框」）----
      //   这里原本还画一条**每格 1px 圆角描边**（`DrawRoundedRectangle(iconRR, …, 1.0f)`，
      //   白色 alpha 0.16 / 缺图标 0.07）。用户明确要求去掉 ⇒ 已删除。
      //   ⚠ 只删**展开态**这一处：收起态微预览本来就没有描边（见下方 9 宫格循环），
      //     所以两态的观感现在是一致的（"框"不再出现在任何一态）。
      //   ⚠ `iconRR` 仍保留给"缺图标"分支用（画一块浅色兜底方块，避免静默透明 —— 见下）。
    } else {
      // 没有图标也要**看得见东西**（不许静默画成透明 —— 那会让"缺图标"伪装成"渲染失败"）
      brush->SetColor(PaletteColor(pale.iconFallback, pale.iconFallback.a));
      rt->FillRoundedRectangle(iconRR, brush.Get());
      if (!it.missing) drawFileGlyph(ix, iy, iconPx);
    }

    // ---- B7b-3（F7 / D19）：运行中指示点 ----
    //   位置：图标**底边中点、圆心距底 1.5 DIP**（直径 4 DIP）⇒ 占 [底−0.5, 底+3.5]。
    //   为什么不按规格的"距图标底 4 DIP"：名称顶就在图标底 +4 DIP
    //   （LayoutEngine::kContentNameGapDip），照抄会正压在名称首行上 ——
    //   第一版就是这么写的，实测 4px 的点被随后绘制的名称盖掉一半（只剩 4 个纯色像素）。
    //   本条同 B7b-2 的圆点：**按真实几何落位，而不是照抄版式假设**。
    //   失效条目不画（灰显优先，避免"已失效但显示在运行"的自相矛盾）。
    if (it.running && !it.missing) {
      const float rdot = 2.0f * scale;
      brush->SetColor(PaletteColor(pale.runningDot, pale.runningDot.a));
      rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ix + iconPx / 2.0f,
                                                  iy + iconPx + 1.5f * scale),
                                    rdot, rdot),
                      brush.Get());
    }

    // 失效徽标：右上角 15 DIP #ffb020 圆 + 深色 "!"
    if (it.missing) {
      const float br = 7.5f * scale;
      const float bx = ix + iconPx - br;
      const float by = iy + br;
      brush->SetColor(Rgba(0xFF, 0xB0, 0x20, 1.0f));
      rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), br, br), brush.Get());
      brush->SetColor(Rgba(0x20, 0x14, 0x00, 1.0f));
      const wchar_t* bang = L"!";
      rt->DrawText(bang, 1, owner.impl_->badgeFormat.Get(),
                   RectF(bx - br, by - br + 1.0f * scale, bx + br, by + br + 1.0f * scale),
                   brush.Get());
    }

    // 名称：11 DIP / 行高 14 / **行数按真实格高定**（D5 的"最多 2 行"仍是上限）+ 末尾截断
    //   ⚠ D32 方形口径：格高被压到 min(95,128)=95 后放不下两行（预算 107 > 95；实测两行名字时
    //     8/9 个格子各溢出约 230 个文字像素到格线以下）⇒ 这里按格高**降为 1 行**（末尾省略号），
    //     名称因此不再越出格底、不压到下一行。非方形口径（格高足够）时仍按 2 行画，行为不变。
    if (!it.name.empty()) {
      const int nameLines = NameLineCapacity((int)cellW, (int)iconPx, scale);
      const float nameTop = iy + iconPx + 4.0f * scale;
      const float nameW = cellW - 8.0f * scale;
      // ---- 2026-10-31：名称水平**居中于图标**（与形变路径 nameBoxAt 同一口径）----
      //   旧式 `cellX + 4·scale` 等价于"居中于**格子**"，而图标在格内并不居中
      //   （横向偏移 = cellOffsetPx = 面板边距 M，由内容块**高**推出）⇒ 静态画面上
      //   名称中心比图标中心**偏左 2.5px**（120dpi 实测）。这就是用户一直看到的"文字偏移"。
      //   ⚠ 必须与 nameBoxAt **同源**（都从 `ix` + 图标尺寸派生），否则 D48 的端点保真会翻。
      const float nameX = ix + (iconPx - nameW) * 0.5f;
      // 2026-10-31：审计（几何原文，见 Impl::LastItemBox 的说明）
      if (i == 0) {
        auto& b = owner.impl_->lastItem[1];
        b.ok = true; b.ix = ix; b.iy = iy; b.isz = iconPx;
        b.nx = nameX; b.ny = nameTop; b.nw = nameW;
        b.nh = kNameLineDip * (float)nameLines * scale;   // 收缩前的名义高（只用于中心 x）
      }
      // ---- D33：名称可用高度不足时**等比收缩**（只缩名称，不动图标）----
      //   格高 85px 时可用仅 12.5px < 一行 17.5px ⇒ 不限缩就会越出格底压到下一行
      //   （探针实测：越界文字像素 328）。收缩下限 0.55 保证仍可读。
      const float nameAvail = NameAvailHeightPx((int)cellW, (int)iconPx, scale);
      const float nameNeed = kNameLineDip * (float)nameLines * scale;
      float nameShrink = (nameAvail > 0.0f && nameNeed > 0.0f) ? (nameAvail / nameNeed) : 1.0f;
      if (nameShrink > 1.0f) nameShrink = 1.0f;
      if (nameShrink < 0.55f) nameShrink = 0.55f;
      IDWriteTextLayout* layout =
          owner.CachedNameLayout(it.name, 0, nameW,
                           kNameLineDip * (float)nameLines * scale * nameShrink,
                           kNameLineDip * scale * nameShrink);
      if (layout) {
        DrawContentText(layout, nameX, nameTop, pale.nameText,
                        (it.missing ? 0.60f : 1.0f) * (isDragSourceCell ? 0.32f : 1.0f));
      }
    }
    if (applyPressScale) {
      rt->SetTransform(savedCellXf);
      rt->PopAxisAlignedClip();
    }
  }

  // ---- 2026-10-28（P1-3）：拖入**插入位**指示条 ----
  //   产品一直在算插入位（`FolderWindow::dropIndex_`），但此前**没有任何渲染消费方**
  //   ⇒ 拖文件到面板上看不出"会插到哪"。这里按缝隙编号画一根胶囊：
  //     · index <  count ⇒ 画在第 index 格的**左缘**；
  //     · index == count ⇒ 画在最后一格的**右缘**（"放到最后"）。
  //   只在展开静止态画（形变期 `layout` 是终态、跟当前容器不同步，画了会飘）。
  //   ⚠ 默认 `dropIndex = -1` ⇒ 既有夹具与探针的像素**逐字节不变**。
  if (sliding) rt->PopAxisAlignedClip();
  if (!in.collapsed && !morphHere && !sliding && !resizeHere && in.dropIndex >= 0 &&
      in.layout.itemsOnPage > 0 && in.dropIndex <= in.layout.itemsOnPage) {
    const int anchor =
        (in.dropIndex < in.layout.itemsOnPage) ? in.dropIndex : (in.layout.itemsOnPage - 1);
    const RECT& c = in.layout.cells[anchor];
    const float gapX = (in.dropIndex < in.layout.itemsOnPage) ? (float)c.left : (float)c.right;
    const float w0 = (std::max)(2.0f, 2.0f * scale);
    const float x = gapX - origin.left + vl;
    const float top = (float)c.top - origin.top + vt;
    const float bottom = (float)c.bottom - origin.top + vt;
    const float inset = (bottom - top) * 0.06f;   // 两端各收 6%：不贴死格边
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        RectF(x - w0 * 0.5f, top + inset, x + w0 * 0.5f, bottom - inset), w0 * 0.5f, w0 * 0.5f);
    brush->SetColor(Rgba(76, 160, 255, 0.95f));
    rt->FillRoundedRectangle(rr, brush.Get());
  }

  // ---- 内部重排跟随图标（仅内部拖动超过阈值后在顶层绘制半透明跟随图，默认关闭）----
  if (!in.collapsed && !morphHere && !sliding && !resizeHere &&
      in.internalDrag.active && in.internalDrag.sourceItemIdx < in.items.size()) {
    const RenderItem& dragIt = in.items[in.internalDrag.sourceItemIdx];
    const float ghostPx = iconPx * 1.06f;
    const float gx = (float)in.internalDrag.cursorClient.x - ghostPx * 0.5f;
    const float gy = (float)in.internalDrag.cursorClient.y - ghostPx * 0.5f;
    ComPtr<ID2D1Bitmap> dragBmp = GetIcon(dragIt.iconPng);
    if (dragBmp) {
      rt->DrawBitmap(dragBmp.Get(), RectF(gx, gy, gx + ghostPx, gy + ghostPx), 0.85f,
                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
      const D2D1_ROUNDED_RECT grr = D2D1::RoundedRect(
          RectF(gx, gy, gx + ghostPx, gy + ghostPx), kIconRadiusDip * scale, kIconRadiusDip * scale);
      brush->SetColor(PaletteColor(pale.iconFallback, pale.iconFallback.a * 0.85f));
      rt->FillRoundedRectangle(grr, brush.Get());
    }
  }

  // ================= B7b-2：分页圆点 =================
  //   布局层（LayoutEngine::Compute）一直在算 `dotCenters`（UI-v8 §5：直径 6 DIP / 间距 8 /
  //   区域高 18 / bottom 2），但**渲染器从来没画过** ⇒ 满员时用户根本看不出还有第 2 页。
  //   口径：当前页 ×1.15，其余 .32；只在**完全展开的静止态**画 —— 形变期画会跟着目标矩形
  //   浮在缩小的窗口里（那时 layout 是终态，不是当前容器）。
  //   ⚠ 2026-11-30（P1-A）：**必须**加 `!morphHere`。形变单趟把交给 RenderPass 的
  //     `expandProgress` 强制写成 1.0（见 `Render()` 的 `s.expandProgress = 1.0`），
  //     所以这里的 `>= 0.999` 在形变全程恒真 ⇒ 圆点会按**终态面板坐标**、
  //     再叠一层 `(vl, vt)` 视口偏移后画出去（形变期那是双重偏移，正确空间是画布坐标）。
  //     实测（探针把画布外扩到能容纳它）：这些像素落在容器外，靠位图边界**碰巧**被裁掉，
  //     所以当前**看不见** —— 属"死绘制 + 位置空间错"的隐患：画布口径一变（外投影留边距
  //     变大、或容器夹取规则变化）就会浮出来。判据与下面插入位指示条同一口径，顺手清掉。
  if (!morphHere && !resizeHere && in.expandProgress > 0.72 && in.layout.dotsVisible &&
      in.layout.dotCount > 1) {
    const double rawP = std::clamp((in.expandProgress - 0.72) / 0.28, 0.0, 1.0);
    const float dotFade = (float)(rawP * rawP * (3.0 - 2.0 * rawP));
    const float dotRise = (1.0f - dotFade) * 3.0f * scale;
    const float r0 = (float)in.layout.dotRadiusDip * scale;
    for (int i = 0; i < in.layout.dotCount && i < 20; ++i) {
      const float weight = (float)std::max(0.0, 1.0 - std::fabs(position - i));
      const float r = r0 * (1.0f + float(LayoutEngine::kActiveDotScale - 1.0) * weight);
      const float cx = (float)(in.layout.dotCenters[i].x - origin.left) + vl;
      const float cy = (float)(in.layout.dotCenters[i].y - origin.top) + vt + dotRise;
      const auto& a = pale.dotInactive;
      const auto& b = pale.dotActive;
      const float alpha = (a.a + (b.a - a.a) * weight) * dotFade;
      brush->SetColor(D2D1::ColorF(a.r + (b.r - a.r) * weight, a.g + (b.g - a.g) * weight,
                                   a.b + (b.b - a.b) * weight, alpha));
      // 活动分页点微胶囊延展，保持圆心与垂直半径不变
      const float rxDot = r * (1.0f + 0.30f * weight);
      if (weight > 0.05f) {
        const D2D1_ROUNDED_RECT pill =
            D2D1::RoundedRect(RectF(cx - rxDot, cy - r, cx + rxDot, cy + r), r, r);
        rt->FillRoundedRectangle(pill, brush.Get());
      } else {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush.Get());
      }
    }
  }

  // ================= 空态 =================
  //   ⚠ 2026-11-30（P1-B）：同样必须加 `!morphHere`。`layout.empty` 是**终态**属性，
  //     形变期恒为真 ⇒ 展开时虚线框 +「空文件夹 / 把桌面上的快捷方式拖进来」两行字
  //     会先按终态面板坐标浮在桌面上，等玻璃长过来再被盖住（空文件夹尤其明显）。
  if (!morphHere && in.layout.empty) {
    // ---- A-1（2026-12-10）：虚线框改为**面板四边内缩 kEmptyDashInsetDip** ----
    //   修前用 UI-v3 的固定 192×92 DIP（`kEmptyDashWDip/H`，已删）：LayoutEngine 把空态
    //   改成 2 列 × 1 行、按 D33 的 68 DIP 方形格计算后没有一方同步 ⇒ 空态面板只有
    //   152×84 DIP，虚线横向溢出 50px、纵向溢出 30px，被画布硬裁；第二行文字像素行
    //   y=78..89 = 面板下缘（零边距）。**10-22 审计的 P1-2 至今未修**。
    //   现在**从面板矩形推导** ⇒ 面板怎么变都不会再溢出（不再有第二处几何真源）。
    const float inset = kEmptyDashInsetDip * scale;
    const float pl = (float)(in.layout.panel.left - origin.left) + vl;
    const float pt = (float)(in.layout.panel.top - origin.top) + vt;
    const float pr = (float)(in.layout.panel.right - origin.left) + vl;
    const float pb = (float)(in.layout.panel.bottom - origin.top) + vt;
    const float dl = pl + inset, dt = pt + inset;
    const float dr = pr - inset, db = pb - inset;
    const float dw = dr - dl, dh = db - dt;
    // 面板比内缩还小时（异常网格）不画：宁可不画，也不要画到面板外被裁一半。
    if (dw > 8.0f * scale && dh > 8.0f * scale) {
      ComPtr<ID2D1StrokeStyle> dashed;
      const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
          D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_DASH, 0.0f);
      owner.impl_->d2d->CreateStrokeStyle(sp, nullptr, 0, dashed.GetAddressOf());
      // 圆角不得大于半边长（内缩后框变小，18 DIP 仍远小于 60/2 = 30，但按实际尺寸夹一次）。
      const float rad = (std::min)((float)kEmptyDashRadiusDip * scale, (std::min)(dw, dh) * 0.5f);
      const D2D1_ROUNDED_RECT dash =
          D2D1::RoundedRect(RectF(dl, dt, dr, db), rad, rad);
      brush->SetColor(PaletteColor(pale.emptyDash, pale.emptyDash.a));
      if (dashed) rt->DrawRoundedRectangle(dash, brush.Get(), 1.0f, dashed.Get());
      else rt->DrawRoundedRectangle(dash, brush.Get(), 1.0f);

      // ---- 两行文案：**在虚线框内**垂直居中；超宽/超高时按比例缩字号 ----
      //   修前文案按 `dy + 8 / dy + 44 / dy + 80`（DIP）绝对定位 —— 那套偏移是"框高 92"
      //   时代的值，框改小后第二行必然压到面板下缘（实测像素行 y=78..89 = 面板下缘 89）。
      //   现在两条都从**框的实际尺寸**推。
      //   ⚠ 为什么不能继续用 `DrawText`：`emptyFormat` 是 WRAP + 段落居中，框变窄后第二行
      //     （12 个汉字 ≈ 132 DIP）会**折行**，折行又把它顶出框底；而 `DrawText` 的矩形高度
      //     一旦大于文本行高，段落居中还会把字甩到矩形中线外。
      //     ⇒ 先量自然宽/高，再按可用宽高**等比缩字号**（与条目名同一套收缩口径）。
      const wchar_t* l1 = L"空文件夹";
      const wchar_t* l2 = L"把桌面上的快捷方式拖进来";
      const float pad = kEmptyTextPadDip * scale;
      const float availW = dw - 2.0f * pad;
      const float availH = dh - 2.0f * pad;
      const float basePx = kEmptyFontDip * scale;
      if (owner.impl_->dwrite && owner.impl_->emptyFormat && availW > 4.0f && availH > 4.0f) {
        struct Line { const wchar_t* t; UINT32 n; theme::Rgba col; };
        const Line lines[2] = {
            {l1, (UINT32)wcslen(l1), pale.emptyPrimary},
            {l2, (UINT32)wcslen(l2), pale.emptySecondary},
        };
        // ① 量自然尺寸：布局宽给 8192 ⇒ 不折行，量到的就是"要多少才画得完"
        //   （与 MeasureBubble 同一套判据口径；不能一开始就按 availW 建，否则量到的
        //     永远 ≤ availW，"是否超宽"判据恒为假 —— 夹具自己证明自己。）
        float natW = 0.0f, natH = 0.0f;
        for (const Line& ln : lines) {
          ComPtr<IDWriteTextLayout> m;
          if (FAILED(owner.impl_->dwrite->CreateTextLayout(ln.t, ln.n, owner.impl_->emptyFormat.Get(),
                                                     8192.0f, 4096.0f, m.GetAddressOf()))) {
            continue;
          }
          DWRITE_TEXT_METRICS tm{};
          if (FAILED(m->GetMetrics(&tm))) continue;
          natW = (std::max)(natW, tm.width);
          natH += tm.height;
        }
        // ② 收缩比：宽、高各算一次取小者；夹在 [kEmptyTextMinShrink, 1]
        float shrink = 1.0f;
        if (natW > availW && natW > 0.0f) shrink = (std::min)(shrink, availW / natW);
        if (natH > availH && natH > 0.0f) shrink = (std::min)(shrink, availH / natH);
        if (shrink < kEmptyTextMinShrink) shrink = kEmptyTextMinShrink;
        // ③ 按收缩后的字号重建 layout 并绘制。
        //   ⚠ 绘制用的 layout 必须按 **availW** 建（不是 8192）：`emptyFormat` 是
        //     TEXT_ALIGNMENT_CENTER，布局宽 8192 会把字居中到 x≈4096 —— 直接画到画布外。
        //   ⚠ 段落对齐改 NEAR：`emptyFormat` 是 PARAGRAPH_ALIGNMENT_CENTER，布局高给 4096
        //     会把字甩到 y≈2048。行高由 metrics 给出后自己逐行累加，位置完全可控。
        float h1 = 0.0f, h2 = 0.0f;
        ComPtr<IDWriteTextLayout> lay1, lay2;
        for (int i = 0; i < 2; ++i) {
          const Line& ln = lines[i];
          ComPtr<IDWriteTextLayout>& lay = (i == 0) ? lay1 : lay2;
          if (FAILED(owner.impl_->dwrite->CreateTextLayout(ln.t, ln.n, owner.impl_->emptyFormat.Get(),
                                                     availW, 4096.0f, lay.GetAddressOf()))) {
            continue;
          }
          lay->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
          if (shrink < 1.0f) {
            const DWRITE_TEXT_RANGE all{0, ln.n};
            lay->SetFontSize(basePx * shrink, all);
          }
          DWRITE_TEXT_METRICS tm{};
          if (FAILED(lay->GetMetrics(&tm))) continue;
          if (i == 0) h1 = tm.height; else h2 = tm.height;
        }
        const float total = h1 + h2;
        float y = dt + (dh - total) * 0.5f;   // 两行整体在框内垂直居中
        for (int i = 0; i < 2; ++i) {
          IDWriteTextLayout* lay = (i == 0) ? lay1.Get() : lay2.Get();
          if (!lay) continue;
          DrawContentText(lay, dl + pad, y, lines[i].col, lines[i].col.a);
          y += (i == 0) ? h1 : h2;
        }
      }
    }
  }
  if (resizeHere) {
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->PopAxisAlignedClip();
  }
}

}  // namespace mf
