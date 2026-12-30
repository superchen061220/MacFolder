#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>

namespace mf::probe::render {
void Cases::Bubbles(const std::wstring& outDir) {
  // ================= B7b-3b/3c（2026-10-28）：自绘气泡 =================
  //   为什么这一节放在渲染门禁里（而不是 widget）：气泡出图**不需要窗口** ——
  //   `RenderBubble` 只吃工厂、吐 CPU 缓冲。窗口/ULW 那一层属人工验收（真机看一眼）。
  gate.Row(L"\n## B7b-3b/3c 气泡（tooltip / 反馈）");
  {
    BubbleMetrics mShort, mLong, mClip, mHi;
    BubbleInput bShort;
    bShort.text = L"记事本";
    bShort.dpi = 96;
    mShort = renderer.MeasureBubble(bShort);

    BubbleInput bLong = bShort;
    bLong.text = L"Visual Studio Code 安装程序（用户）";
    mLong = renderer.MeasureBubble(bLong);

    BubbleInput bClip = bLong;
    bClip.maxTextWidthPx = 120;
    mClip = renderer.MeasureBubble(bClip);

    BubbleInput bHi = bShort;
    bHi.dpi = 144;
    mHi = renderer.MeasureBubble(bHi);

    // ① 量测自洽：高 = 行高 + 上下内边距（96dpi: 17 + 12 = 29）
    gate.Check(L"气泡：短文本量测成功且高 = 行高+内边距", mShort.ok && mShort.h == 29,
          L"h=" + std::to_wstring(mShort.h) + L" ok=" + std::to_wstring((int)mShort.ok));
    gate.Check(L"气泡：短文本未被判截断", mShort.ok && !mShort.truncated,
          L"truncated=" + std::to_wstring((int)mShort.truncated));
    // ② 宽度单调：更长的文本 ⇒ 更宽（否则说明量的是固定宽，判据会全假）
    gate.Check(L"气泡：文本更长 ⇒ 气泡更宽", mLong.ok && mLong.w > mShort.w + 20,
          L"短=" + std::to_wstring(mShort.w) + L" 长=" + std::to_wstring(mLong.w));
    // ③ 上限：给了 maxTextWidthPx ⇒ 判截断、且宽 = 上限 + 2×内边距（96dpi: 120 + 20 = 140）
    gate.Check(L"气泡：超上限被判截断且宽=上限+内边距", mClip.ok && mClip.truncated && mClip.w == 140,
          L"w=" + std::to_wstring(mClip.w) + L" trunc=" + std::to_wstring((int)mClip.truncated));
    // ④ DPI 缩放：144dpi 的高应为 96dpi 的 1.5 倍（±1px 取整）
    gate.Check(L"气泡：DPI 144 ⇒ 高度按 1.5× 放大", mHi.ok && mHi.h >= 43 && mHi.h <= 45,
          L"h96=" + std::to_wstring(mShort.h) + L" h144=" + std::to_wstring(mHi.h));

    RenderSurface bs;
    BubbleMetrics got;
    const bool drew = renderer.RenderBubble(bShort, &bs, &got);
    gate.Check(L"气泡：出图成功且尺寸 == 量测结果",
          drew && bs.w == mShort.w && bs.h == mShort.h,
          L"drew=" + std::to_wstring((int)drew) + L" w=" + std::to_wstring(bs.w) + L"x" +
              std::to_wstring(bs.h));
    if (drew) {
      // ⑤ 圆角外**真的透明**（左上角 2×2）：ULW 下不透明就会露出一块黑角
      const bool cornerClear = bs.AlphaAt(0, 0) == 0 && bs.AlphaAt(1, 1) == 0 &&
                               bs.AlphaAt(bs.w - 1, 0) == 0;
      gate.Check(L"气泡：圆角外逐像素透明", cornerClear,
            L"a00=" + std::to_wstring(bs.AlphaAt(0, 0)) + L" a11=" + std::to_wstring(bs.AlphaAt(1, 1)));
      // ⑥ 底足够实且呈磨砂半透明玻璃质感（200 ≤ alpha ≤ 245），顶部迎光亮边强于底缘
      const int ca = bs.AlphaAt(bs.w / 2, bs.h / 2);
      gate.Check(L"气泡：中心底色足够实（alpha≥200）", ca >= 200, L"alpha=" + std::to_wstring(ca));
      const int bgA = bs.AlphaAt(bs.w / 2, 3);
      const uint8_t* topPx = bs.Px(bs.w / 2, 0);
      const uint8_t* botPx = bs.Px(bs.w / 2, bs.h - 1);
      const int topLum = (int)(0.114 * topPx[0] + 0.587 * topPx[1] + 0.299 * topPx[2]);
      const int botLum = (int)(0.114 * botPx[0] + 0.587 * botPx[1] + 0.299 * botPx[2]);
      gate.Check(L"气泡磨砂玻璃：顶部半透明（200≤A≤245）且顶缘高光亮于底缘",
                 bgA >= 200 && bgA <= 245 && topLum > botLum,
                 L"bgA=" + std::to_wstring(bgA) + L" topLum=" + std::to_wstring(topLum) +
                     L" botLum=" + std::to_wstring(botLum));
      // ⑦ 文本真的画上了：中部行带里"接近白"的像素 ≥ 8（深色档 = 白字）
      int white = 0;
      for (int y = bs.h / 2 - 6; y <= bs.h / 2 + 6; ++y) {
        for (int x = 2; x < bs.w - 2; ++x) {
          const uint8_t* p = bs.Px(x, y);
          if (p[3] > 200 && p[2] > 200 && p[1] > 200 && p[0] > 200) ++white;
        }
      }
      gate.Check(L"气泡：文字像素存在（中部行带白点≥8）", white >= 8, L"white=" + std::to_wstring(white));
      // ⑧ 确定性：同一输入连画两次逐字节相同（否则 ULW 会每次闪一下）
      RenderSurface bs2;
      const bool drew2 = renderer.RenderBubble(bShort, &bs2);
      gate.Check(L"气泡：同输入两次出图逐字节相同",
            drew2 && bs2.w == bs.w && bs2.h == bs.h && bs2.bgra == bs.bgra,
            L"drew2=" + std::to_wstring((int)drew2));
      const std::wstring bp = outDir.empty() ? std::wstring() : outDir + L"\\B7b3c-bubble.png";
      if (!bp.empty()) {
        Renderer::SavePng(bp, bs);
        gate.Row(L"对照图：" + bp);
      }
    }

    // ⑨ 截断判定（3b 的"该不该弹"）：同一个 95px 格子里，短名不截断、超长名截断
    const bool tShort = renderer.NameTruncatedInCell(L"邮件", 95, 95, 96);
    const bool tLong =
        renderer.NameTruncatedInCell(L"Windows PowerShell 命令行工具（管理员）", 95, 95, 96);
    gate.Check(L"名称截断判定：短名不截断", !tShort, L"实测=" + std::to_wstring((int)tShort));
    gate.Check(L"名称截断判定：超长名判为截断", tLong, L"实测=" + std::to_wstring((int)tLong));
  }
}

void Cases::Shadow(const std::wstring& outDir) {
  // ================= B7b-4a（2026-10-28）：外投影（窗口留边距）=================
  //   判据分三层：① 画布真的外扩 ② 环带里**真的有暗像素**（投影画上了）
  //   ③ **容器内逐像素不变** —— 这一条是"投影没压到玻璃上"的可判定形式，
  //      比"看边缘有没有变黑"硬（那是目测，且抗锯齿边缘天然有差异）。
  gate.Row(L"\n## B7b-4a 外投影");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(400, 300, 96, 96);
    li.workArea = MakeRect(0, 0, 1920, 1080);
    li.dpi = 96;
    const LayoutResult lay = LayoutEngine::Compute(li);
    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    for (int i = 0; i < 9 && i < (int)icons.size(); ++i) {
      RenderItem it;
      it.name = icons[(size_t)i].name;
      it.iconPng = icons[(size_t)i].png;
      base.items.push_back(it);
    }
    const int m = 24;   // 96dpi 的 24 DIP
    RenderInput withShadow = base;
    withShadow.shadowMarginPx = m;
    // 窗口比内容大一圈 ⇒ 位图也要跟着大（否则 ULW 拉伸）：与 FolderWindow 的做法一致
    RECT vp{lay.widget.left - m, lay.widget.top - m, lay.widget.right + m, lay.widget.bottom + m};
    withShadow.viewportOverride = vp;

    RenderSurface s0, s1;
    const bool ok0 = renderer.Render(base, &s0);
    const bool ok1 = renderer.Render(withShadow, &s1);
    const int expW = (lay.widget.right - lay.widget.left) + 2 * m;
    const int expH = (lay.widget.bottom - lay.widget.top) + 2 * m;
    gate.Check(L"外投影：画布 = 内容包围盒 + 2×margin",
          ok1 && s1.w == expW && s1.h == expH,
          L"实测=" + std::to_wstring(s1.w) + L"x" + std::to_wstring(s1.h) + L" 期望=" +
              std::to_wstring(expW) + L"x" + std::to_wstring(expH));
    if (ok0 && ok1) {
      // ② 环带里真的有暗像素：取容器正上方一条带（panel 上边往上 margin/2 到 margin）
      const int px0 = lay.panel.left - lay.widget.left;   // 容器在**内容坐标系**里的左缘
      const int py0 = lay.panel.top - lay.widget.top;
      const int panelW = lay.panel.right - lay.panel.left;
      int ringDark = 0;
      for (int y = 0; y < m; ++y) {
        for (int x = px0 + m; x < px0 + panelW - m; ++x) {
          const int sx = x + m, sy = y;   // 内容坐标 → 位图坐标（外扩了 margin）
          if (!s1.InBounds(sx, sy)) continue;
          const uint8_t* p = s1.Px(sx, sy);
          if (p[3] > 0 && p[3] < 250 && p[0] < 60 && p[1] < 60 && p[2] < 60) ++ringDark;
        }
      }
      gate.Check(L"外投影：容器上方的环带里确有暗像素（投影真的画上了）", ringDark > 500,
            L"dark=" + std::to_wstring(ringDark));
      // ③ 容器内**逐像素不变**：投影只能画在容器外
      //   ⚠ 比较区必须**内缩一个圆角半径**：四个圆角以外、包围盒以内的那几块像素
      //     本来就不属于玻璃（圆角是透明的），投影落在那里是**对的**（实测 diff=904
      //     ≈ 4 个圆角，第一版没内缩就报红 —— 那是断言写窄了，不是产品错）。
      int diffInside = 0;
      const int rc = (int)std::lround(Renderer::kPanelRadiusDip * 1.0);
      for (int y = rc; y < lay.panel.bottom - lay.panel.top - rc; ++y) {
        for (int x = rc; x < panelW - rc; ++x) {
          const uint8_t* a = s0.Px(px0 + x, py0 + y);
          const uint8_t* b = s1.Px(px0 + x + m, py0 + y + m);
          if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2] || a[3] != b[3]) ++diffInside;
        }
      }
      gate.Check(L"外投影：容器内逐像素不变（投影没压到玻璃上）", diffInside == 0,
            L"diff=" + std::to_wstring(diffInside));
      // ③b 四角超椭圆本体内同样逐像素不变（防止圆角描边切进 n=4.5 超椭圆玻璃四角发暗）
      int diffCorners = 0;
      const int panelH = lay.panel.bottom - lay.panel.top;
      const float rCorner = (float)Renderer::kPanelRadiusDip;
      const float sqPow = theme::Geometry{}.squirclePower;
      for (int y = 0; y < panelH; ++y) {
        for (int x = 0; x < panelW; ++x) {
          if (x >= rc && x < panelW - rc && y >= rc && y < panelH - rc) continue;
          const float sdf =
              theme::SquircleSdf((float)x + 0.5f, (float)y + 0.5f, (float)panelW, (float)panelH,
                                 rCorner, sqPow);
          if (sdf >= -1.5f) continue;
          const uint8_t* a = s0.Px(px0 + x, py0 + y);
          const uint8_t* b = s1.Px(px0 + x + m, py0 + y + m);
          if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2] || a[3] != b[3]) ++diffCorners;
        }
      }
      gate.Check(L"外投影：超椭圆四角玻璃内逐像素不变（投影不切入四角发暗）", diffCorners == 0,
            L"diffCorners=" + std::to_wstring(diffCorners));
      // ④ 位图四角必须仍透明（投影不是一块实心底）
      gate.Check(L"外投影：画布四角仍完全透明",
            s1.AlphaAt(0, 0) == 0 && s1.AlphaAt(s1.w - 1, 0) == 0 && s1.AlphaAt(0, s1.h - 1) == 0,
            L"a00=" + std::to_wstring(s1.AlphaAt(0, 0)));
      const std::wstring sp = outDir.empty() ? std::wstring() : outDir + L"\\B7b4a-shadow.png";
      if (!sp.empty()) {
        Renderer::SavePng(sp, s1);
        gate.Row(L"对照图：" + sp);
      }
    }
    // ④b 收起态：投影必须画在**标签之前**（否则会把白色标签字压暗）
    //   判据选"标签区里最亮的像素仍为 255"：若投影画在标签之后，
    //   0.2 左右的黑色会被乘上去 ⇒ 最亮像素掉到 ~200（这条能干净地区分顺序对错）。
    {
      // 收起态要**单独算一份布局**（带 label + collapsed）：展开态布局里 labelRect 是空的，
      //   拿它去量"标签有没有被压暗"只会量到 0（第一版就这么报的 maxR=0）。
      LayoutInput lc = li;
      lc.collapsed = true;
      lc.label = L"文件夹";
      const LayoutResult layC = LayoutEngine::Compute(lc);
      const RECT cbx = layC.collapsedWidgetRect;
      RenderInput cb = base;
      cb.layout = layC;
      cb.collapsed = true;
      cb.items.clear();
      cb.label = L"文件夹";
      RenderInput cs = cb;
      cs.shadowMarginPx = m;
      cs.viewportOverride = MakeRect(cbx.left - m, cbx.top - m, (cbx.right - cbx.left) + 2 * m,
                                     (cbx.bottom - cbx.top) + 2 * m);
      RenderSurface sc, ss;
      const bool okc = renderer.Render(cb, &sc) && renderer.Render(cs, &ss);
      int maxR = 0;
      if (okc) {
        const RECT lr = layC.labelRect;
        const int lx = lr.left - cbx.left + m;
        const int ly = lr.top - cbx.top + m;
        for (int y = ly; y < ly + (lr.bottom - lr.top); ++y) {
          for (int x = lx; x < lx + (lr.right - lr.left); ++x) {
            if (!ss.InBounds(x, y)) continue;
            maxR = std::max(maxR, (int)ss.Px(x, y)[2]);
          }
        }
      }
      gate.Check(L"外投影：收起态标签仍是纯白（投影画在标签之前，没把名字压暗）",
            okc && maxR >= 250, L"maxR=" + std::to_wstring(maxR));
      // 固定大画布里的浮点视口。两次渲染只差标签，差分可排除玻璃与图标。
      RenderInput anim = base;
      lc.collapsed = false;
      anim.layout = LayoutEngine::Compute(lc);
      anim.morphBlockRect = anim.layout.collapsedWidgetRect;
      anim.viewportOverride = MakeRect(cbx.left - 100, cbx.top - 90, 360, 360);
      for (bool reverse : {false, true}) {
        for (int step : {1, 2, 3, 10, 18, 30, 38}) {
          const float grow = step * 0.92f;
          anim.viewportF = {cbx.left - grow, cbx.top - grow,
                            cbx.right + grow, cbx.bottom + grow};
          anim.morphReversed = reverse;
          anim.expandProgress = reverse ? 1.0 - step * 0.01 : step * 0.01;
          anim.label.clear();
          RenderSurface blank, named;
          bool drawn = renderer.Render(anim, &blank);
          anim.label = lc.label;
          drawn = drawn && renderer.Render(anim, &named);
          const auto frame = renderer.morphContainerAuditForTest();
          int left = 360, right = -1, top = 360;
          if (drawn) {
            for (int y = 0; y < 360; ++y) {
              for (int x = 0; x < 360; ++x) {
                if (named.Px(x, y)[2] <= blank.Px(x, y)[2] + 20) continue;
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
              }
            }
          }
          const float dx = (left + right + 1 - frame.l - frame.r) * 0.5f;
          const float dy = top - frame.b;
          gate.Check(L"固定画布缩放：文件夹名称居中并紧贴当帧容器下方",
                     drawn && frame.valid && right >= left && std::abs(dx) <= 2.0f &&
                     dy >= -1.0f && dy <= 16.0f,
                     L"step=" + std::to_wstring(step) + L" dx=" + std::to_wstring(dx) + L" dy=" + std::to_wstring(dy));
        }
      }
      const std::wstring cp = outDir.empty() ? std::wstring() : outDir + L"\\B7b4a-shadow-collapsed.png";
      if (okc && !cp.empty()) {
        Renderer::SavePng(cp, ss);
        gate.Row(L"对照图：" + cp);
      }
    }

    // ⑤ margin=0 ⇒ 与不带该字段时**逐字节相同**（老契约不受影响）
    RenderInput zero = base;
    zero.shadowMarginPx = 0;
    RenderSurface s2;
    const bool ok2 = renderer.Render(zero, &s2);
    gate.Check(L"外投影：margin=0 时出图与基线逐字节相同",
          ok2 && s2.bgra == s0.bgra, ok2 ? L"一致" : L"渲染失败");
  }
}
}  // namespace mf::probe::render
