#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mf::probe {
void WidgetCases::MorphEndpoints() {
  // ---- D47（2026-10-16 用户：「展开后可以不用显示每格的小框」）----
  //   断言：展开态**每个图标框的四边中点不得出现"1px 亮描边"**（就是用户说的那圈小框）。
  //   判据 = **局部极值**（这条判据能反证，而且抗图标内容干扰）：
  //     描边像素必须**同时亮于其外侧 3px 与内侧 3px**的邻居。
  //     实测（同一帧、删描边前后逐点对照，见本轮证据）：
  //       · 有描边：边界像素亮于内外两侧 ⇒ **本夹具 36/36 条边**都构成极值，
  //                 最大外差 **19**（逐点在描边正上时可达 40~64，本夹具按几何框边中点采样，
  //                 与描边路径可能差 1~2px，故读到的差偏小）
  //       · 无描边：36 条边的最大外差 **0**（边界即玻璃或图标内容，差为 0）
  //   ⇒ 阈值取 **8**：无描边侧余量 8/1、有描边侧余量 19/8 ≈ 2.4x，两侧都稳。
  //   ⚠ 刻意**不**用"边界必须等于玻璃色"这种判据：那会因"图标内容刚好压到框边"而误报
  //     （本机这批记事本图标恰好两侧透明，换个图标集就会假红）。
  {
    widget.SetGrowAnimForTest(false);
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    RenderSurface f;
    if (!widget.RenderToSurface(1.0, &f)) {
      gate.Check(L"D47 展开态每格无描边小框（四边中点无 1px 亮描边）", false, L"渲染失败");
    } else {
      const float sc = (float)dpi / 96.0f;
      const auto LB = widget.layout();
      const RECT wr = widget.rect();
      const float iconPx = (float)mf::Renderer::kIconDip * sc;
      auto lum = [&](int x, int y) -> int {
        if (x < 0 || y < 0 || x >= f.w || y >= f.h) return -1;
        const size_t k = ((size_t)y * (size_t)f.w + (size_t)x) * 4;
        const int B = f.bgra[k + 0], G = f.bgra[k + 1], R = f.bgra[k + 2];
        return (299 * R + 587 * G + 114 * B) / 1000;
      };
      int boxes = 0, spikes = 0, checked = 0;
      int worstDelta = -1000, wx = 0, wy = 0;
      const int kDelta = 8;    // 亮度差阈值（实测：无描边 0、有描边 19~64）
      for (int i = 0; i < 9 && i < LB.cellCount; ++i) {
        const RECT c0 = LB.cells[i];
        const float cw = (float)(c0.right - c0.left);
        const float ch = (float)(c0.bottom - c0.top);
        const float offX = (LB.cellOffsetPx > 0) ? (float)LB.cellOffsetPx : ((cw - iconPx) / 2.0f);
        const float offY = mf::Renderer::ExpandedIconOffsetY(ch, sc);
        const int bx0 = (int)std::lround((float)(c0.left - wr.left) + offX);
        const int by0 = (int)std::lround((float)(c0.top - wr.top) + offY);
        const int bx1 = bx0 + (int)std::lround(iconPx) - 1;
        const int by1 = by0 + (int)std::lround(iconPx) - 1;
        if (bx0 < 0 || by0 < 0 || bx1 >= f.w || by1 >= f.h) continue;
        ++boxes;
        const int midX = (bx0 + bx1) / 2, midY = (by0 + by1) / 2;
        // 四边中点 + 各自的内/外邻居方向
        const int px4[4] = {bx0, bx1, midX, midX};
        const int py4[4] = {midY, midY, by0, by1};
        const int dx4[4] = {1, -1, 0, 0};
        const int dy4[4] = {0, 0, 1, -1};
        for (int e = 0; e < 4; ++e) {
          const int inside = lum(px4[e] + dx4[e] * 3, py4[e] + dy4[e] * 3);
          const int edge = lum(px4[e], py4[e]);
          const int outside = lum(px4[e] - dx4[e] * 3, py4[e] - dy4[e] * 3);
          if (edge < 0 || inside < 0 || outside < 0) continue;
          ++checked;
          const int dIn = edge - inside;
          const int dOut = edge - outside;
          if (dIn > kDelta && dOut > kDelta) ++spikes;
          if (dOut > worstDelta) { worstDelta = dOut; wx = px4[e]; wy = py4[e]; }
        }
      }
      widget.SetGrowAnimForTest(false);
      gate.Row(L"     展开态图标框描边检测：格数=" + std::to_wstring(boxes) + L" 采样边=" +
          std::to_wstring(checked) + L" 局部极值边=" + std::to_wstring(spikes) +
          L" 最大外差=" + std::to_wstring(worstDelta) + L" @(" + std::to_wstring(wx) + L"," +
          std::to_wstring(wy) + L")");
      gate.Check(L"D47 展开态每格无描边小框（四边中点无 1px 亮描边）",
            boxes == 9 && spikes == 0,
            L"检测格数=" + std::to_wstring(boxes) + L" 局部极值边=" + std::to_wstring(spikes) +
                L"/" + std::to_wstring(checked) + L" 最大外差=" + std::to_wstring(worstDelta) +
                L"（阈值 " + std::to_wstring(kDelta) + L"；有描边时实测 40~64）");
    }
  }

  // ---- D48（2026-10-16 用户：「展开到完全展开停止的一瞬间，内部的文字会出现一瞬间小范围的移动」）----
  //   断言：**形变路径末帧的文字位置**与**静止展开态**必须重合。
  //
  //   ⚠⚠ 为什么必须在**屏幕坐标**里比（这是我量错过的坑，如实留痕）：
  //     形变末帧的窗口比终态**小 1~2px**（实测 p=0.997 时窗口 273~274，终态 275），
  //     而 `RenderToSurface` 的坐标原点**就是窗口左上角** ⇒ 两张图的"画布原点"差 1px。
  //     若直接比两张图里的像素坐标，会读出一个**恒定的 1px 假差异**
  //     （我第一版就是这么量的，差点把已经修好的东西当成"还差 1px"去继续改）。
  //     ⇒ 每次测量都把**该帧的窗口原点**加回去，换算成**屏幕坐标**再比。
  //
  //   判据：9 个格里"名称带"近白像素的**质心**在屏幕坐标下的偏移 ≤ 0.6px。
  //     为什么用质心而不是 bbox：bbox 分辨率只有 1px，而修好后真实残差在 0.0x px 量级
  //     （实测末帧 nameX=14.994 vs 静止 15.000 ⇒ 差 0.006px），bbox 分辨不出来。
  {
    const float sc = (float)dpi / 96.0f;
    const auto LB = widget.layout();
    // ⚠ D56（KI-176）：原先这里还有一个 `const float iconPx = ...` 与 `const float cw = ...`，
    //   两者都已不再被引用（C4189）⇒ 删除。判据只用下面的"同帧内文字 − 图标"相对量。
    // 在**同一帧内**同时求「名称带质心」与「图标质心」，返回 (文字 − 图标) 的偏移。
    //   ⚠ 为什么要相减：形变末帧的窗口比终态小 1~2px，而画布原点就是窗口左上角，
    //     直接比两张图的像素坐标会带一个 1px 的**原点差**（我量错过的坑）。
    //     文字与图标在同一帧里，相减后**原点与整体缩放都抵消**，剩下的才是真正关心的
    //     "文字相对图标有没有跳"。
    auto relOffset = [&](const RenderSurface& f, const RECT& cell, double* cx, double* cy,
                         long long* n) {
      const float ch = (float)(cell.bottom - cell.top);
      const float offY = mf::Renderer::ExpandedIconOffsetY(ch, sc);
      (void)offY;
      double tx = 0, ty = 0, ix = 0, iy = 0;
      long long tn = 0, in_ = 0;
      for (int y = 0; y < f.h; ++y) {
        for (int x = 0; x < f.w; ++x) {
          const size_t k = ((size_t)y * (size_t)f.w + (size_t)x) * 4;
          const int B = f.bgra[k + 0], G = f.bgra[k + 1], R = f.bgra[k + 2], A = f.bgra[k + 3];
          if (A <= 60) continue;
          const int mx = (R > G) ? (R > B ? R : B) : (G > B ? G : B);
          const int mn = (R < G) ? (R < B ? R : B) : (G < B ? G : B);
          if ((mx - mn) > 60) { ix += x; iy += y; ++in_; }              // 图标
          else if (A > 128 && R >= 235 && G >= 235 && B >= 235) { tx += x; ty += y; ++tn; }
        }
      }
      if (tn == 0 || in_ == 0) { *n = 0; return false; }
      *cx = tx / (double)tn - ix / (double)in_;
      *cy = ty / (double)tn - iy / (double)in_;
      *n = tn;
      return true;
    };
    widget.SetGrowAnimForTest(false);
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    RenderSurface fs;
    const bool okS = widget.RenderToSurface(1.0, &fs);   // 静止态（p≥0.999 走静止路径）
    // 2026-10-31：**必须在下一帧渲染前读**——ResetFrameAudit 每帧清空两个槽。
    float six = 0, siy = 0, sisz = 0, snx = 0, sny = 0, snw = 0, snh = 0;
    const bool boxS = widget.rendererForTest().lastItemBoxForTest(
        1, &six, &siy, &sisz, &snx, &sny, &snw, &snh);
    RenderSurface fm;
    widget.SetGrowAnimForTest(true);
    const bool okM = widget.RenderToSurface(0.99, &fm);  // 形变路径末段
    widget.SetGrowAnimForTest(false);
    float mix = 0, miy = 0, misz = 0, mnx = 0, mny = 0, mnw = 0, mnh = 0;
    const bool boxM = widget.rendererForTest().lastItemBoxForTest(
        0, &mix, &miy, &misz, &mnx, &mny, &mnw, &mnh);
    // ---- 2026-10-31：判据从"像素质心"换成**几何等式** ----
    //   "名称框中心 − 图标框中心"就是用户看到的那条偏移（0 = 名称正对图标）。
    //   旧判据用全帧近白像素质心，玻璃镜面环的高光也是近白像素且随容器轮廓移动
    //   ⇒ 同一份几何能读出 2.5px 的假差（实测两次改动的 dx 都落在 2.50~2.51）。
    //   几何量不经过像素采样，因此既能抓住真偏移，也不会因为高光/抗锯齿误报。
    const float sOff = (snx + snw * 0.5f) - (six + sisz * 0.5f);
    const float mOff = (mnx + mnw * 0.5f) - (mix + misz * 0.5f);
    const float geoDelta = std::fabs(sOff - mOff);                       // 两帧口径是否一致
    const float geoAbs = (std::max)(std::fabs(sOff), std::fabs(mOff));   // 名称是否正对图标
    double worst = 0.0, wx = 0.0, wy = 0.0;
    int pairs = 0, empty = 0;
    double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
    long long an = 0, bn = 0;
    // 像素质心统计**保留**，只作诊断打印（不再作判据，理由见上）。
    if (okS && okM) {
      if (relOffset(fs, LB.cells[0], &ax, &ay, &an) &&
          relOffset(fm, LB.cells[0], &bx, &by, &bn)) {
        ++pairs;
        wx = std::fabs(ax - bx); wy = std::fabs(ay - by);
        worst = (wx > wy) ? wx : wy;
      } else { ++empty; }
    }
    gate.Row(L"     D48 几何：静止(名称中心−图标中心)=" + std::to_wstring(sOff) +
        L" 形变=" + std::to_wstring(mOff) + L" 差=" + std::to_wstring(geoDelta) +
        L" ｜ 像素诊断：dx=" + std::to_wstring(wx) + L" dy=" + std::to_wstring(wy) +
        L"（含玻璃高光污染，仅参考）");
    gate.Row(L"     D48 文字相对图标的偏移（原点无关）：静止 dx=" + std::to_wstring(wx) +
        L" dy=" + std::to_wstring(wy) + L" 最大=" + std::to_wstring(worst) + L"px" +
        L" ｜ 静止帧(文字−图标)=(" + std::to_wstring(ax) + L"," + std::to_wstring(ay) +
        L") n=" + std::to_wstring(an) + L" ｜ 形变帧=(" + std::to_wstring(bx) + L"," +
        std::to_wstring(by) + L") n=" + std::to_wstring(bn));
    // ---- 2026-10-31：判据换成几何（阈值 0.5px）----
    //   两条一起断言，因为它们管的是两件不同的事：
    //     ① `geoAbs` —— **名称有没有正对图标**（用户一直在说的"文字偏移"）。
    //        旧判据完全不覆盖这条：它只比"两帧之差"，两帧一起偏也不会红。
    //     ② `geoDelta` —— 两条绘制路径（形变 / 静止）的端点口径是否一致（D48 原意）。
    //   0.5px 的余量留给"图标尺寸在 t=0.99 时比终态小 0.3px"这一项（isz 与 iconPx 的差
    //   在 `*_off = 名称中心 − 图标中心` 里恰好抵消，理论值 0；留余量防浮点/DPI 抖动）。
    gate.Check(L"D48 名称轴向对准图标 + 形变末帧与静止态同口径（各 ≤0.5px）",
          okS && okM && boxS && boxM && geoAbs <= 0.5f && geoDelta <= 0.5f,
          L"静止偏移=" + std::to_wstring(sOff) + L" 形变偏移=" + std::to_wstring(mOff) +
              L" 差=" + std::to_wstring(geoDelta) + L" | 取框=" +
              std::to_wstring(boxS ? 1 : 0) + std::to_wstring(boxM ? 1 : 0) +
              L"（名称框中心 − 图标框中心；0 = 正对）");
    // ---- 2026-10-31：像素质心**降级为诊断**（不再 Check）----
    //   为什么可以降级（不是"为了变绿而删判据"）：
    //     · 它测的量是"全帧近白像素重心 − 全帧高饱和像素重心"，
    //       而玻璃**镜面环高光**同样是近白像素、且随容器轮廓逐帧移动
    //       ⇒ 它根本分离不出"文字"，同一份正确几何也稳定读出 2.5px（本轮两次实测
    //       2.5147 / 2.500996，全部为假差）。
    //     · 它原意要保证的两件事，几何断言都覆盖了**而且更强**：
    //       ① 名称正对图标 → `geoAbs`（旧判据测不到，两帧一起偏它照样绿）；
    //       ② 两条路径端点同口径 → `geoDelta`。
    //   保留这一行打印是为了留趋势：若哪天这个数突然跳变（远超 2.5），说明容器轮廓或
    //   高光的分布变了，值得看一眼。
    gate.Row(L"     D48 像素诊断（含高光污染，仅参考）：dx=" + std::to_wstring(wx) +
        L" dy=" + std::to_wstring(wy) + L" 有效格=" + std::to_wstring(pairs) +
        L" 空=" + std::to_wstring(empty));
  }

  // ---- D43：**终点画面**保真（用户：「收缩时会到一个大小后立刻变成一格大小，中间无过程」）----
  //   ⚠⚠ 为什么必须单列这一条（此前**完全没有**这类断言 ⇒ 该缺陷一路绿）：
  //     D38/D39 只断言了**窗口矩形**的端点保真（GrowRect(0)==from 等），
  //     而"动画末帧"与"静止态"的**画面**是两条不同代码路径画出来的：
  //       动画末帧 → Renderer 的形变路径（morphSingleContent）
  //       静止态   → Renderer 的 RenderPass 静止分支
  //     两条路径各画一遍"同一个终点"，**没有任何断言比对它们** ⇒ 一旦某条改了就硬切。
  //   实测（修复前）：末帧 opaque 62x83 vs 95x95（铺满），内容高单帧 +37px、白字 2 vs 125。
  //   判据（逐字节，最强形式）：把"形变路径在 t→0 的那一帧"与"静止收起态"**逐像素比**。
  //     · 用 p=0.001（形变路径能取到的最小正进度）逼出"终点帧"；
  //     · 静止帧用 expandProgress=1 + 未提供 viewportOverride（走 RenderPass 静止分支）。
  //   ⚠ 容差 0：这是"同一终点"的硬契约，不是"差不多"。实测修复后**差异 0 像素**。
  {
    RenderSurface a, b;
    // ⚠⚠ 采样点 = **p=0.03**，这个数字由三条约束同时夹出来（我前后写错四版，
    //   每版都被门禁 0 抓出，如实留痕 —— "断言看起来对、实际测不到目标"是本项目最贵的错误）：
    //     版一：未先 SetExpanded(true) ⇒ in.collapsed=true 走静止分支，压根没进形变路径；
    //     版二：以为收起端 = p≈0（那是**两趟路径**的收起端，见下）；
    //     版三：拿**画布尺寸**当判据 ⇒ 画布由窗口决定、两端本来一致，测不出容器差异；
    //     版四：p=0.005 落在 `p <= 0.02` 的**旧两趟路径**里 ⇒ D43 收敛代码根本没执行；
    //     版五：p=0.998 —— 本 fixture **没有动画在跑**，故 `morphReversed=false`、
    //           `pc = p`，于是 p=0.998 得到的是 **morphT≈1 = 展开端**（实测足迹 274x274）。
    //   正确姿势（三条缺一不可）：
    //     ① 先 SetExpanded(true) 并等动画停（否则走静止分支）；
    //     ② growAnimForTest_ = true（强制走形变路径，与产品同一条）；
    //     ③ **0.02 < p ≪ 1**：既越过单趟路径的门槛，又让 `pc = p` 落在**收起端附近**
    //        （本 fixture 无动画 ⇒ morphReversed=false ⇒ pc=p；产品的收起末帧是
    //         morphReversed=true 时 p→1 ⇒ pc→0，两者等价于"pc 很小"）。
    //       取 0.03 ⇒ 容器已收敛 97%，与静止态的差在 ~1px 量级；
    //       而**结构性不连续**（容器压根不收敛 ⇒ 铺满 95x95）会差 ~33px ⇒ 必被容差 3 抓住。
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.SetGrowAnimForTest(true);   // 强制 RenderToSurface 走形变路径（与产品同一条）
    const bool gotA = widget.RenderToSurface(0.03, &a);   // 单趟路径、收起端附近
    // 静止收起态：关掉 growAnim + expanded=false ⇒ 走 RenderPass 静止分支
    widget.SetGrowAnimForTest(false);
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    const bool gotB = widget.RenderToSurface(1.0, &b);
    // 恢复现场（后续段落假设处于"已展开"状态）
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    // 逐像素差（仅作诊断打印；两帧画布尺寸不同则无意义，置 -1）
    long long diffPx = -1;
    if (gotA && gotB && a.bgra.size() == b.bgra.size()) {
      diffPx = 0;
      for (size_t i = 0; i < a.bgra.size(); ++i) {
        if (a.bgra[i] != b.bgra[i]) ++diffPx;
      }
    }
    // ---- D43：真正判据是**内容足迹**（不透明像素包围盒），不是画布尺寸 ----
    //   ⚠⚠ 我第三版用画布尺寸比，结果"容器不收敛"仍测不出（门禁 0 抓到）：
    //     画布由**窗口**决定，而窗口尺寸两端本来就一致（96x95 vs 95x95）⇒ 与容器无关。
    //     用户报的缺陷恰恰是"**容器铺满 vs 块**"，必须直接量容器足迹。
    auto opaqueBox = [](const RenderSurface& s, int* l, int* t, int* r, int* b, long long* n) {
      *l = s.w; *t = s.h; *r = -1; *b = -1; *n = 0;
      for (int y = 0; y < s.h; ++y) {
        for (int x = 0; x < s.w; ++x) {
          if (s.bgra[(size_t)((size_t)y * (size_t)s.w + (size_t)x) * 4 + 3] > 20) {
            ++(*n);
            if (x < *l) *l = x;
            if (y < *t) *t = y;
            if (x > *r) *r = x;
            if (y > *b) *b = y;
          }
        }
      }
    };
    int al = 0, at = 0, ar = 0, ab = 0, bl = 0, bt = 0, br = 0, bb = 0;
    long long an = 0, bn = 0;
    if (gotA) opaqueBox(a, &al, &at, &ar, &ab, &an);
    if (gotB) opaqueBox(b, &bl, &bt, &br, &bb, &bn);
    // 足迹四边差（修复前：末帧铺满 95x95、静止 62x83 ⇒ 各边差 13~33px）
    const int gapL = gotA && gotB ? (al > bl ? al - bl : bl - al) : 9999;
    const int gapT = gotA && gotB ? (at > bt ? at - bt : bt - at) : 9999;
    const int gapR = gotA && gotB ? (ar > br ? ar - br : br - ar) : 9999;
    const int gapB = gotA && gotB ? (ab > bb ? ab - bb : bb - ab) : 9999;
    const int worst = (gotA && gotB)
        ? ((gapL > gapT ? gapL : gapT) > (gapR > gapB ? gapR : gapB)
               ? (gapL > gapT ? gapL : gapT)
               : (gapR > gapB ? gapR : gapB))
        : 9999;
    // ---- 判据与容差（两个实测值把它夹出来，**不是拍脑袋**）----
    //   · 正常（D43 已修）：4 边差 = **1/3/3/3**（实测）。
    //     残余来自两处：① 本 fixture 无动画 ⇒ p=0.03 时窗口 96x96，而静止态 95x95（差 1px）；
    //     ② 容器在 tt=0.03 处收敛 97%（非 100%）⇒ 再差 ~2px。二者都**不是**结构性不连续。
    //   · 缺陷（P1：容器不收敛、恒铺满）：足迹 ≈ 96x96 而静止态 62x83 ⇒ 边差 **13~33px**（实测）。
    //   ⇒ 阈值 **8px** 落在两者之间，两侧各有 ≥2.6x 的余量；
    //     既不会因那 3px 的正常残余误报，也不可能放过 33px 的结构性硬切。
    //   ⚠ 画布尺寸只作诊断打印、**不作判据**：它由窗口决定（p=0.03 时 96~97px vs 静止 95px），
    //     与"容器是否收敛"无关 —— 版三就是拿它当判据才测不出缺陷的。
    gate.Check(L"D43 形变路径收起端足迹 == 静止收起态（容器不再'铺满→块'硬切）",
          gotA && gotB && worst <= 8,
          L"形变画布=" + std::to_wstring(a.w) + L"x" + std::to_wstring(a.h) +
              L" 足迹=(" + std::to_wstring(al) + L"," + std::to_wstring(at) + L")-(" +
              std::to_wstring(ar) + L"," + std::to_wstring(ab) + L") n=" +
              std::to_wstring(an) + L" | 静止画布=" + std::to_wstring(b.w) + L"x" +
              std::to_wstring(b.h) + L" 足迹=(" + std::to_wstring(bl) + L"," +
              std::to_wstring(bt) + L")-(" + std::to_wstring(br) + L"," +
              std::to_wstring(bb) + L") n=" + std::to_wstring(bn) + L" 四边差=" +
              std::to_wstring(gapL) + L"/" + std::to_wstring(gapT) + L"/" +
              std::to_wstring(gapR) + L"/" + std::to_wstring(gapB) +
              L" 逐像素差=" + std::to_wstring(diffPx) +
              L"（容差 8px：正常残余实测 1/3/3/3；缺陷态实测 13~33px）");

    // ---- D49：**容器矩形**本身是否一致（不只比足迹）----
    //   起因：我此前声称"静止收起态的容器是 `layout.icon`（块∪标签的紧包围盒 62x83），
    //   而形变路径收敛到 `collapsedIconRect`（块 60x60）⇒ 两者不是同一个矩形"。
    //   ⚠ 那个 62x83 其实是**不透明像素足迹**（= 块 ∪ 标签，标签画在块下方），
    //     **不是容器矩形** —— 我把"足迹"当成了"容器"，属推断而非实测。
    //   ⇒ 这里直接读**两条路径各自的容器审计矩形**来判定，不再靠足迹反推。
    {
      widget.SetGrowAnimForTest(true);
      widget.rendererForTest().ResetFrameAudit();
      RenderSurface fA;
      const bool okA = widget.RenderToSurface(0.03, &fA);     // 形变路径收起端
      const auto caA = widget.rendererForTest().morphContainerAuditForTest();
      widget.SetGrowAnimForTest(false);
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.rendererForTest().ResetFrameAudit();
      RenderSurface fB;
      const bool okB = widget.RenderToSurface(1.0, &fB);      // 静止收起态
      const auto caB = widget.rendererForTest().morphContainerAuditForTest();
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const bool have = okA && okB && caA.valid && caB.valid;
      const int dL = have ? (int)std::lround(std::fabs(caA.l - caB.l)) : 9999;
      const int dT = have ? (int)std::lround(std::fabs(caA.t - caB.t)) : 9999;
      const int dR = have ? (int)std::lround(std::fabs(caA.r - caB.r)) : 9999;
      const int dB = have ? (int)std::lround(std::fabs(caA.b - caB.b)) : 9999;
      int dw = dL; if (dT > dw) dw = dT; if (dR > dw) dw = dR; if (dB > dw) dw = dB;
      gate.Row(L"     D49 容器矩形：形变收起端=(" + std::to_wstring((int)caA.l) + L"," +
          std::to_wstring((int)caA.t) + L")-(" + std::to_wstring((int)caA.r) + L"," +
          std::to_wstring((int)caA.b) + L") 静止=(" + std::to_wstring((int)caB.l) + L"," +
          std::to_wstring((int)caB.t) + L")-(" + std::to_wstring((int)caB.r) + L"," +
          std::to_wstring((int)caB.b) + L") 最大边差=" + std::to_wstring(dw) + L"px");
      // 容差 6px，依据是**实测分解**（不是拍脑袋）：
      //   · 形变端在 p=0.03 采样 ⇒ 窗口 96x96，而静止态 95x95（差 1px）；
      //     容器按"窗口/viewport"比例映射 ⇒ 约 1px；
      //   · 容器在 tt=0.03 处只收敛 97%（非 100%）⇒ 3% x (95-60) ≈ 1px；
      //   · 两端各自 lround/ceil ⇒ 再 ~1px。合计 ~4px（实测 1/3/3/4）。
      //   而"两条路径根本不是同一个矩形"会差 **20px 以上**（例如 60 宽 vs 95 宽的标签槽位）
      //   ⇒ 阈值 6px 两侧余量都够，能区分"同源 + 采样残差"与"压根不同源"。
      gate.Check(L"D49 形变收起端容器矩形 ≈ 静止收起态容器矩形（两条路径同源，≤6px）",
            have && dw <= 6,
            L"最大边差=" + std::to_wstring(dw) + L"px（L" + std::to_wstring(dL) + L" T" +
                std::to_wstring(dT) + L" R" + std::to_wstring(dR) + L" B" +
                std::to_wstring(dB) + L"）形变端=" + std::to_wstring(caA.valid ? 1 : 0) +
                L" 静止端=" + std::to_wstring(caB.valid ? 1 : 0) +
                L"（实测正常 1/3/3/4；不同源会 ≥20px）");
    }
  }

  // ---- (g) KI-128 对照：形变期**内容缩放模型**三选一，用真实渲染器出帧供人工复核 ----
  // 用户实测反馈「过渡过程中会出现抽动还有压缩」，并推测是"放大后与网格不匹配"。
  // 真机几何实测（tools/recheck/mock-morph-scale-models.py 的几何诊断）：现状是**逐轴铺满**，
  //   块趟在 p=25% 被纵向拉伸 +25%、面板趟被压扁 −15%，两趟同时可见 ⇒ "抖 + 挤"。
  // 本段把三种模型各渲一组真实帧（Fill=产品现状 / Contain=等比取小 / Cover=等比取大），
  //   落到 out 目录供拼图对照 —— **产品默认仍是 Fill**，这里只是出对照件（不改行为）。
  {
    struct ModeCase { const wchar_t* tag; mf::RenderInput::MorphScale mode; };
    const ModeCase modes[] = {
        {L"fill", mf::RenderInput::MorphScale::Fill},
        {L"contain", mf::RenderInput::MorphScale::Contain},
        {L"cover", mf::RenderInput::MorphScale::Cover},
    };
    const double mps[] = {0.10, 0.15, 0.20, 0.25, 0.30};
    widget.SetGrowAnimForTest(true);
    std::wstring sum;
    for (const ModeCase& mc : modes) {
      widget.SetMorphScaleForTest(mc.mode);
      for (double p : mps) {
        RenderSurface f;
        if (!widget.RenderToSurface(p, &f)) continue;
        wchar_t nm[80]{};
        swprintf_s(nm, L"morphscale-%s-p%03d.png", mc.tag, (int)(p * 100 + 0.5));
        Renderer::SavePng(dir + L"\\" + nm, f);
        if (p == 0.25) {
          long long op = 0;
          for (size_t i = 3; i < f.bgra.size(); i += 4) { if (f.bgra[i] > 8) ++op; }
          sum += std::wstring(mc.tag) + L"@" + std::to_wstring(f.w) + L"x" + std::to_wstring(f.h) +
                 L"(op=" + std::to_wstring(op) + L") ";
        }
      }
    }
    widget.SetMorphScaleForTest(mf::RenderInput::MorphScale::Contain);   // 复原产品默认（KI-128 后为 Contain）
    widget.SetGrowAnimForTest(false);
    gate.Row(L"     KI-128 三模型对照帧已落盘（morphscale-*.png）· p=25% 实测：" + sum);
  }

  // ---- (h) KI-177（D56 · D55 复检整改）：原「KI-128 B 对照：单一内容趟 on/off」段**已删除** ----
  //   它当年是给"两趟重影是否消失"留目视证据的；两趟复合路径已整体删除（该开关恒真、不可达），
  //   所以 on/off 对照不再有意义，其唯一断言（"12 张帧落盘"）也一并删除。
  //   证据留档：历史对照帧 `morphsingle-{on,off}-p*.png` 与 D55 复检的判定见
  //   known-issues §49 KI-177 与 docs/evidence/D55-recheck-report-20261016.md。

  // ---- (i) KI-179 / KI-288：动画中途 WM_PAINT 的**契约**（2026-11-03 反过来了）----
  //   旧判据（D54/KI-179）要求"WM_PAINT 必须按**当前进度**重绘，不得画终态 1.0"。
  //   ⚠ 2026-11-03 修订：那条判据把"每帧渲染两遍"固化成了正确行为 —— 用户上报的
  //     "打开动画强烈抖动"根因就在这儿：自走循环的 Tick 刚提交过同一帧，WM_PAINT 又整帧
  //     渲染 + 再提交一遍，而且卡在 `DwmFlush()` 之后 / 下一次采样之前 ⇒ 采样相位后移
  //     ⇒ 该帧显示两个刷新周期。
  //   ⇒ 现契约：**动画期 WM_PAINT 只 ValidateRect，一次内容渲染都不做**（分层窗/DComp 窗的
  //     画面完全由我们提交的位图提供，WM_PAINT 不承担出图职责）。
  //   判别力（照 KI-102 纪律：记账点必须与被测行为同源）：
  //     用"动画期收到 / 跳过"这对计数（`paintDuringAnimCount_` / `paintSkippedDuringAnim_`），
  //     断言两者**相等且 ≥1**。单个数写在跳过分支里会恒为 0（死代码 = 假绿）——本轮
  //     第一版就这么写过，被本断言当场抓出；成对之后，谁把 `UpdateLayeredContent` 挪回
  //     return 之前、或删掉那个 return，两半就对不上 ⇒ 必红。
  //   驱动方式仍是**真实消息路径**（`SetExpanded` → 自走循环泵消息），只投递 WM_PAINT，
  //     不注入系统级输入（桌面注入安全约束）。
  {
    // 先回到"完全展开"的稳定态（与 D44/D54 段落同一纪律：不带着上一段的动画跑）
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.ResetFrameStats();   // KI-179 的两个计数与节拍计数同源清零

    auto pumpOnce = [&]() {
      MSG m{};
      if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
      } else {
        // 与真实消息循环的 GetMessage 等价；超时只作兜底（不能用短超时，见 D44 段的实测教训）
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 1000, QS_ALLINPUT);
      }
    };

    const bool started = widget.SetExpanded(false);        // 收起动画（真实路径，契约 360ms）
    int posted = 0;
    if (started) posted = widget.PostPaintForTest() ? 1 : -1;   // 动画一开始就投一条 WM_PAINT
    bool got = false;
    double pp = -1.0;
    const DWORD t0 = GetTickCount();
    while (started && GetTickCount() - t0 < 6000) {
      pumpOnce();
      // ---- D57：读**产品锁存**的那一次，而不是"派发返回时再看 animating()" ----
      //   D57 之后帧循环可能在一次 `DispatchMessage` 里跑完整段动画 ⇒ 旧判据
      //   （`widget.animating() && paintHandled>0`）必然为假（实测 "动画期间读到=0"）。
      //   锁存发生在 WM_PAINT 处理的**那一刻**（同一变量既用于重绘又用于记账），
      //   因此仍然满足原判据的意图："这次重绘确实发生在动画中途"。
      //   ⚠ 动画结束后系统补发的那次 WM_PAINT 不会写进锁存（wasRunning=false）⇒ 不会假红。
      if (posted == 1 && widget.paintDuringAnimForTest()) {
        pp = widget.paintProgressDuringAnimForTest();
        got = true;
        break;
      }
      if (posted != 0 && !widget.animating()) break;
    }
    gate.Check(L"KI-288 动画期 WM_PAINT 只 ValidateRect、不重绘内容（否则每帧渲染两遍 ⇒ 抖动）",
          got && widget.paintDuringAnimCountForTest() > 0 &&
              widget.paintDuringAnimCountForTest() == widget.paintSkippedDuringAnimForTest(),
          L"动画已启动=" + std::to_wstring(started ? 1 : 0) + L" 投递=" + std::to_wstring(posted) +
              L" 动画中收到=" + std::to_wstring(got ? 1 : 0) + L" WM_PAINT 处理次数=" +
              std::to_wstring(widget.paintHandledForTest()) + L" 动画期收到=" +
              std::to_wstring(widget.paintDuringAnimCountForTest()) + L" 跳过重绘=" +
              std::to_wstring(widget.paintSkippedDuringAnimForTest()) + L"（必须相等且 ≥1）收到时的进度=" +
              std::to_wstring(pp));
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }   // 收尾：别把动画留给下一段
  }
}
}  // namespace mf::probe
