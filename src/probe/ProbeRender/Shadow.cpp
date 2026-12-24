#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"
#include <algorithm>
#include <cmath>

namespace mf::probe::render {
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
