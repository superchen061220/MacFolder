#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"
#include "ui/GlassShader.h"
#include "ui/Material.h"
#include "ui/Theme.h"
#include <algorithm>

namespace mf::probe::render {
struct StateCase {
  const wchar_t* name;
  GridSpec grid;
  int items;
  bool collapsed;
  bool empty;
  UINT dpi;
  int expectedRows = 0;  // 0 表示铺满配置行数
};

void Cases::StateMatrix(bool injectBreak) {
  const StateCase cases[] = {
      {L"收起态(12项)", GridSpec{3, 3}, 12, true, false, 96},
      // KI-266（2026-10-30）：0 条目的收起态 —— 新增文件夹就是这个状态，
      //   修前是一块**空玻璃**（实拍确认），现在是 9 个空位。
      {L"收起态(0项)",  GridSpec{3, 3}, 0,  true, true,  96},
      {L"3x3(9项)",     GridSpec{3, 3}, 9,  false, false, 96},
      {L"4x4(16项)",    GridSpec{4, 4}, 16, false, false, 96},
      {L"5x4(20项)",    GridSpec{5, 4}, 20, false, false, 96},
      {L"5x4(9项两行)", GridSpec{5, 4}, 9, false, false, 120, 2},
      {L"3x3(1项一行)", GridSpec{3, 3}, 1, false, false, 144, 1},
      {L"空态",         GridSpec{3, 3}, 0,  false, true,  96},
      // ---- A6 的 DPI 矩阵（125% / 150% / 200%）----
      // ⚠ 复检补入：此前**只有 96 与 192**，而 A6 要求 125/150/200% 三档 ——
      //   120(=125%) 与 144(=150%) 两档在**像素级**上从未被断言过（只有 LayoutEngine
      //   的 DIP 等式断言覆盖，那验不到"落屏真的按 DPI 缩放、不错位"）。
      {L"3x3@120dpi(125%)", GridSpec{3, 3}, 9, false, false, 120},
      {L"3x3@144dpi(150%)", GridSpec{3, 3}, 9, false, false, 144},
      {L"3x3@192dpi(200%)", GridSpec{3, 3}, 9, false, false, 192},
  };

  gate.Check(L"状态矩阵有可循环使用的图标", !icons.empty(), L"");
  if (icons.empty()) return;
  for (const auto& c : cases) {
    gate.Row(std::wstring(L"\n## ") + c.name);

    LayoutInput li;
    li.grid = c.grid;
    li.itemCount = c.items;
    li.anchor = MakeRect(anchor.left, anchor.top, ScaleDipLocal(96, c.dpi),
                         ScaleDipLocal(96, c.dpi));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, c.dpi), ScaleDipLocal(1080, c.dpi));
    li.dpi = c.dpi;
    // （2026-10-15 D29：`li.dir` 已删除 —— 面板改为以块中心对称放大，无方向概念）
    LayoutResult lay = LayoutEngine::Compute(li);
    if (!lay.ok) {
      gate.Check(L"layout 有效", false, L"ok=false");
      continue;
    }

    RenderInput in;
    in.layout = lay;
    in.collapsed = c.collapsed;
    in.dpi = c.dpi;
    const int nItems = c.empty ? 0 : c.items;
    for (int i = 0; i < nItems; ++i) {
      RenderItem it;
      it.name = icons[(size_t)(i % icons.size())].name;
      it.iconPng = icons[(size_t)(i % icons.size())].png;
      it.missing = icons[(size_t)(i % icons.size())].missing;
      in.items.push_back(it);
    }

    RenderSurface s;
    if (!renderer.Render(in, &s)) {
      gate.Check(L"渲染成功", false, L"Render 返回 false");
      continue;
    }
    const int expW = lay.widget.right - lay.widget.left;
    const int expH = lay.widget.bottom - lay.widget.top;
    gate.Check(L"画布尺寸 = 包围盒", s.w == expW && s.h == expH,
          L"实测=" + std::to_wstring(s.w) + L"x" + std::to_wstring(s.h) + L" 期望=" +
              std::to_wstring(expW) + L"x" + std::to_wstring(expH));

    // ---- A6 的直接判据：物理像素必须**精确**等于 DIP × dpi/96（"不错位"的可判定形式）----
    //   ⚠⚠ 2026-10-16（D36 轮）**修正陈旧期望**：本段原先调 `PanelWidthDip()/PanelHeightDip()`
    //     当作契约，但那两个函数是 **D32 之前的旧契约**（固定 92 DIP 格距 + 16 内边距）。
    //     D33 起产品路径 = `面板 = 2M + n×S`，其中 S = kTileStepDip、M 由内容块高推（D36）。
    //     ⇒ 旧式子与现行契约无关，本段在 D33 落地后就一直报红（21 条）。
    //     现改为**按现行契约独立手算**（仍不调被测函数，保持 A6 原本的可反证意图：
    //     "落屏真的按 dpi/96 缩放了吗"——若漏乘 dpi，下面的等式必然报红）。
    if (!c.empty) {
      const int S = LayoutEngine::ScaleDip(LayoutEngine::kTileStepDip, c.dpi);
      const int gpx = LayoutEngine::ScaleDip(LayoutEngine::kIconDip, c.dpi);
      const int contentH = gpx + LayoutEngine::ScaleDip(LayoutEngine::kContentNameGapDip, c.dpi) +
                           LayoutEngine::ScaleDip(LayoutEngine::kContentNameLineDip, c.dpi);
      int ref = (contentH < S) ? contentH : S;
      int m = (S - ref + 1) / 2;
      const int mn = LayoutEngine::ScaleDip(LayoutEngine::kPadMinDip, c.dpi);
      if (m < mn) m = mn;
      const int wantPanelW = 2 * m + c.grid.cols * S;
      const int wantPanelH = 2 * m + (c.expectedRows ? c.expectedRows : c.grid.rows) * S;
      gate.Check(L"DPI 缩放：面板物理宽 = 2M + 列数×S（S/M 按 dpi 换算）",
            (lay.panel.right - lay.panel.left) == wantPanelW,
            L"实测=" + std::to_wstring(lay.panel.right - lay.panel.left) + L" 期望=" +
                std::to_wstring(wantPanelW) + L" (dpi=" + std::to_wstring(c.dpi) + L" S=" +
                std::to_wstring(S) + L" M=" + std::to_wstring(m) + L")");
      gate.Check(L"DPI 缩放：面板物理高 = 2M + 行数×S（S/M 按 dpi 换算）",
            (lay.panel.bottom - lay.panel.top) == wantPanelH,
            L"实测=" + std::to_wstring(lay.panel.bottom - lay.panel.top) + L" 期望=" +
                std::to_wstring(wantPanelH) + L" (dpi=" + std::to_wstring(c.dpi) + L")");
      // 格子也必须是物理像素：S DIP 的格子在 120/144/192 dpi 下按各自换算
      gate.Check(L"DPI 缩放：格子物理边长 = S DIP × dpi/96",
            (lay.cells[0].right - lay.cells[0].left) == S,
            L"实测=" + std::to_wstring(lay.cells[0].right - lay.cells[0].left) + L" 期望=" +
                std::to_wstring(S));
    }

    // 逐用例落 PNG（人工可看；预乘→直通换算已做）
    const std::wstring png = dir + L"\\" + c.name + L".png";
    gate.Check(L"PNG 已写出", Renderer::SavePng(png, s), png);

    // ---- 关键断言：不透明区域必须**恰好**是面板（或收起态图标块）----
    RECT want{};
    if (c.collapsed) {
      want = RECT{lay.icon.left - lay.widget.left, lay.icon.top - lay.widget.top,
                  lay.icon.right - lay.widget.left, lay.icon.bottom - lay.widget.top};
    } else {
      want = RECT{lay.panel.left - lay.widget.left, lay.panel.top - lay.widget.top,
                  lay.panel.right - lay.widget.left, lay.panel.bottom - lay.widget.top};
    }
    RECT got = OpaqueBBox(s);
    gate.Row(L"     期望不透明框=" + RectStr(want) + L"  实测=" + RectStr(got));
    gate.Check(L"不透明框 = 期望矩形（±3px）", NearRect(got, want, 3),
          L"实测=" + RectStr(got) + L" 期望=" + RectStr(want));

    // P3：对照帧仅关闭投影。白字合成到白底，深字合成到黑底，逐像素检查反向明暗。
    if (!c.collapsed && (c.empty || (c.items == 9 && (c.dpi == 96 || c.dpi == 192)))) {
      for (bool dark : {true, false}) {
        RenderInput sample = in;
        sample.contentDark = dark;
        RenderSurface actual, ref;
        const bool ok = renderer.Render(sample, &actual);
        sample.omitTextShadowForTest = true;
        const bool paired = ok && renderer.Render(sample, &ref) && ref.w == actual.w &&
                            ref.h == actual.h && actual.bgra.size() == ref.bgra.size();
        int upper = 0, lower = 0;
        if (paired) {
          for (size_t p = 0; p + 3 < ref.bgra.size(); p += 4) {
            const int delta = (int)actual.bgra[p + 1] - ref.bgra[p + 1];
            const int alpha = (int)actual.bgra[p + 3] - ref.bgra[p + 3];
            if ((dark ? alpha - delta : delta) < 25) continue;
            const int y = (int)(p / 4 / ref.w);
            if (y < (want.top + want.bottom) / 2) ++upper;
            else ++lower;
          }
        }
        gate.Check((std::wstring(L"P3 ") + (c.empty ? L"空态两行" : L"名称") +
              (dark ? L"白字暗影" : L"深字亮影") + std::to_wstring(c.dpi)).c_str(),
              paired && upper > 10 && lower > 10,
              std::to_wstring(upper) + L"/" + std::to_wstring(lower));
        if (!c.empty && c.dpi == 96) {
          sample.expandProgress = 0.9;
          sample.viewportOverride = lay.widget;
          sample.morphBlockRect = lay.collapsedWidgetRect;
          const bool noShadow = renderer.Render(sample, &ref);
          sample.omitTextShadowForTest = false;
          gate.Check(dark ? L"P3 形变名称白字有投影" : L"P3 形变名称深字有投影",
                noShadow && renderer.Render(sample, &actual) && actual.bgra != ref.bgra, L"");
        }
      }
    }

    // ---- 圆角：角点必须**透明**（直角的话这里会是不透明）----
    // 收起态的 96×96 图标块同样是圆角（24），故两种情形用**同一个真实测量**，不再特判。
    {
      const bool cornerOpaque = s.AlphaAt(want.left, want.top) > 0;
      // 破坏模式（门禁 0）：把"角点应透明"**反过来期望**，该断言必须因此报红
      const bool expectCornerTransparent = !injectBreak;
      gate.Check(L"面板左上角透明（圆角生效）",
            expectCornerTransparent ? (!cornerOpaque) : cornerOpaque,
            L"角点 alpha=" + std::to_wstring(s.AlphaAt(want.left, want.top)));
      // 圆心方向 1/4 半径处的点应当不透明（证明透明只发生在角上，不是整块没画）
      const int r = (c.collapsed ? Renderer::kCollapsedRadiusDip : Renderer::kPanelRadiusDip) *
                    (int)c.dpi / 96;
      const int px = want.left + r, py = want.top + r;
      gate.Check(L"圆角内侧不透明（不是整块缺失）", s.InBounds(px, py) && s.AlphaAt(px, py) > 0,
            L"(" + std::to_wstring(px) + L"," + std::to_wstring(py) + L") alpha=" +
                std::to_wstring(s.AlphaAt(px, py)));
    }

    // ---- 内部必须是"有材质"的（不是全透明空心）----
    {
      const int cx = (want.left + want.right) / 2;
      const int cy = (want.top + want.bottom) / 2;
      // 2026-10-22：本轮试过"中心近乎全透"（用户要"不要白色底"），随纯 alpha 方案一并回退。
      //   原因与去处见 `theme::Tint::baseAlpha` 注释：那种观感要靠 GPU 折射撑，不是削 alpha。
      gate.Check(L"中心像素不透明且 alpha 合理", s.InBounds(cx, cy) && s.AlphaAt(cx, cy) >= 40,
            L"alpha=" + std::to_wstring(s.AlphaAt(cx, cy)));
    }

    // ---- B7a-2 保底材质：顶缘内高光（UI-v8 §3 `--glass-hi`）----
    //   判据用"同一高度的两条带"对比（顶部 2px vs 其下 5px），避免被面板里的图标/文字干扰。
    if (!c.collapsed && !c.empty) {
      const double hi = MeanLuma(s, want.left + 8, want.top + 1, want.right - 8, want.top + 3);
      const double fall = MeanLuma(s, want.left + 8, want.top + 6, want.right - 8, want.top + 8);
      // 门禁 0：破坏模式下把期望反转（要求"顶部不更亮"），该断言必须报红。
      const bool expectHi = !injectBreak;
      gate.Check(L"B7a-2 顶缘内高光：顶部 2px 比其下更亮",
            expectHi ? (hi > fall + 2.0) : (hi <= fall),
            L"hi=" + std::to_wstring((int)hi) + L" 其下=" + std::to_wstring((int)fall));
    }

    if (!c.collapsed && !c.empty) {
      // ---- 首格图标：必须**颜色丰富 + 有饱和像素**（下限按实测留足余量）----
      //   实测标定：图标**没画出来**时该区 13 色 / 0 饱和；图标正常时数百色 / 数百饱和。
      const RECT cell = lay.cells[0];
      const int x0 = cell.left - lay.widget.left, y0 = cell.top - lay.widget.top;
      const int x1 = x0 + 92 * (int)c.dpi / 96, y1 = y0 + 60 * (int)c.dpi / 96;
      const int colors = CountColors(s, x0, y0, x1, y1);
      const int sat = CountSaturated(s, x0, y0, x1, y1, 40);
      gate.Check(L"首格图标有真实内容（颜色数≥60 且 饱和像素≥20）", colors >= 60 && sat >= 20,
            L"颜色数=" + std::to_wstring(colors) + L" 饱和=" + std::to_wstring(sat));

      // ---- 名称带：必须有像素（文字真的排上了）----
      const int ny0 = y0 + 56 * (int)c.dpi / 96;
      const int opaqueName = CountOpaque(s, x0, ny0, x0 + 92 * (int)c.dpi / 96, ny0 + 30 * (int)c.dpi / 96);
      gate.Check(L"名称带画上了文字", opaqueName > 0, L"不透明像素=" + std::to_wstring(opaqueName));

      // ---- 失效徽标：找 #ffb020 附近色 ----
      int badge = 0;
      for (int i = 0; i < in.layout.itemsOnPage && i < (int)in.items.size(); ++i) {
        if (!in.items[(size_t)i].missing) continue;
        const RECT cc = lay.cells[i];
        const int bx = cc.left - lay.widget.left, by = cc.top - lay.widget.top;
        badge += CountNearColor(s, bx, by, bx + 92 * (int)c.dpi / 96, by + 60 * (int)c.dpi / 96,
                                0xFF, 0xB0, 0x20, 26);
      }
      const bool anyMissing = std::any_of(in.items.begin(), in.items.end(),
                                          [](const RenderItem& r) { return r.missing; });
      if (anyMissing) {
        gate.Check(L"失效徽标 #ffb020 出现", badge > 0, L"匹配像素=" + std::to_wstring(badge));
      } else {
        gate.Row(L"     （本用例无失效条目 → 徽标断言不适用）");
      }
    }

    if (c.empty && !c.collapsed) {
      // ---- A-1（2026-12-10）：空态虚线框 = **面板四边内缩 kEmptyDashInsetDip** ----
      //   ⚠ 修前这里按 UI-v3 的 192×92 硬编码算"期望框"，而产品早就不画那个尺寸了
      //     ⇒ 断言量的是一个**产品里不存在的矩形**（假绿）。现在按现行契约算。
      //   ⚠ 必须限定 `!c.collapsed`：收起态的空文件夹走的是"9 个空位"分支（KI-266），
      //     根本没有虚线框 —— 修前这条断言对收起态也跑，靠 0.22 的空位方块凑够亮像素，
      //     是彻底的假绿。
      const int inset = Renderer::kEmptyDashInsetDip * (int)c.dpi / 96;
      const int dl = want.left + inset, dt = want.top + inset;
      const int dr = want.right - inset, db = want.bottom - inset;
      // ① 几何：虚线框必须完整落在画布内（这条是 10-22 P1-2 的直接判据，修前必红）
      gate.Check(L"A-1 空态虚线框完整落在画布内（四边都不被硬裁）",
            dl >= 0 && dt >= 0 && dr <= s.w && db <= s.h && dr > dl && db > dt,
            L"框=" + RectStr(RECT{dl, dt, dr, db}) + L" 画布=" + std::to_wstring(s.w) + L"x" +
                std::to_wstring(s.h));
      // ② 四条边**各自**都真的画出了虚线（只数 3px 边带，避开圆角与文字）。
      //    为什么逐边判而不是只看顶边：修前左右边在 x=−25 / x=177、底边在 y=114，
      //    全部在画布外 ⇒ 逐边判会当场报红，而"只看顶边"那条修前就是绿的。
      const double innerMean = MeanLuma(s, dl + 8, dt + 8, dr - 8, db - 8);
      const double thr = innerMean + 8.0;
      const int topN = CountBrighterThan(s, dl, dt, dr, dt + 3, thr);
      const int botN = CountBrighterThan(s, dl, db - 3, dr, db, thr);
      const int lefN = CountBrighterThan(s, dl, dt, dl + 3, db, thr);
      const int rigN = CountBrighterThan(s, dr - 3, dt, dr, db, thr);
      gate.Check(L"A-1 虚线四条边都画出（顶/底/左/右逐边计数）",
            topN > 10 && botN > 10 && lefN > 10 && rigN > 10,
            L"顶=" + std::to_wstring(topN) + L" 底=" + std::to_wstring(botN) + L" 左=" +
                std::to_wstring(lefN) + L" 右=" + std::to_wstring(rigN) + L" 内部均值=" +
                std::to_wstring((int)innerMean));
      // ③ 两行文案已画，且**全部落在虚线框内**（修前第二行像素行 y=78..89 = 面板下缘，零边距）
      const int text = CountOpaque(s, dl, dt, dr, db);
      gate.Check(L"A-1 空态两行文案已画（且都在虚线框内）", text > 100,
            L"框内不透明像素=" + std::to_wstring(text));
      // ④ 面板下缘 3 行内**不得**有文字像素：内缩 12 DIP 后虚线底边在 want.bottom−12，
      //    这条带子里只应该有玻璃本身。文字一旦漏到底边外（修前的实况）这里就会报红。
      const int spill = CountBrighterThan(s, want.left + 4, want.bottom - 3, want.right - 4,
                                          want.bottom, innerMean + 30.0);
      gate.Check(L"A-1 文字不贴面板下缘（下缘 3px 带内无文字）", spill == 0,
            L"下缘带亮像素=" + std::to_wstring(spill));
    }

    // ---- KI-266（2026-10-30）：空文件夹的收起态必须有 9 个空位 ------------------
    //   判据用**面积占比**而不是"中心行游程"：实测第一版游程判据踩到玻璃高光带
    //   （gap 只有 tileW/24 ≈ 4px，在抗锯齿下与方块粘连 ⇒ 游程恒 1）。
    //   这里统计"块内亮于 min+0.7(max−min) 的像素占比"：九宫格约占 20–30%，
    //   空玻璃只有边缘高光（个位数百分比）。上下界都判 ⇒ 既不假绿也不假红。
    if (c.collapsed && c.items == 0) {
      // 0 项 ⇒ 必须画满 9 个空位（**接线判据**，见 Renderer::emptySlotDrawsForTest 的注释：
      //   像素判据在本项目会被玻璃镜面环 246 污染，正确画面反而判红）。
      const int slots = renderer.emptySlotDrawsForTest();
      gate.Check(L"空文件夹：收起态画出 9 个空位（不是空玻璃）", slots == 9,
            L"实测=" + std::to_wstring(slots) + L" 期望=9");
    }

    if (c.collapsed && c.items > 0) {
      // 收起态：3×3 微预览区域必须有内容；12 项 → `9+` 角标必须出现
      const int mx = want.left + 8 * (int)c.dpi / 96;
      const int my = want.top + 8 * (int)c.dpi / 96;
      const int colors = CountColors(s, mx, my, mx + 80 * (int)c.dpi / 96, my + 80 * (int)c.dpi / 96);
      const int sat = CountSaturated(s, mx, my, mx + 80 * (int)c.dpi / 96,
                                     my + 80 * (int)c.dpi / 96, 40);
      gate.Check(L"微预览区有真实内容（颜色数≥60 且 饱和像素≥20）", colors >= 60 && sat >= 20,
            L"颜色数=" + std::to_wstring(colors) + L" 饱和=" + std::to_wstring(sat));
      // 96px 方块的第九格为 [64,88)²。与第九格留空的九项帧比较，排除图标颜色干扰。
      RenderInput sample = in;
      sample.items.resize(9);
      sample.items[8].iconPng = icons[0].png;
      RenderSurface nine, blank, ten, alternate;
      bool ok = renderer.Render(sample, &nine);
      sample.items[8].iconPng.clear();
      ok = ok && renderer.Render(sample, &blank);
      sample.items.resize(10);
      ok = ok && renderer.Render(sample, &ten);
      sample.items[8].iconPng = icons[0].png;
      ok = ok && renderer.Render(sample, &alternate);
      gate.Check(L"P3 九项保留第九个微预览", ok && nine.bgra != blank.bgra, L"");
      gate.Check(L"P3 十项起更换第九个图标不改变画面", ok && ten.bgra == alternate.bgra, L"");
      const int badgeX = want.left + 76, badgeY = want.top + 76;
      const double badge = ok ? MeanLuma(ten, badgeX - 6, badgeY - 6, badgeX + 6, badgeY + 6) : 0;
      const double control = ok ? MeanLuma(blank, badgeX - 6, badgeY - 6, badgeX + 6, badgeY + 6) : 0;
      gate.Check(L"P3 角标位于第九格中心", ok && badge > control + 30,
            std::to_wstring(badge) + L"/" + std::to_wstring(control));
      // 125% 下 60×80 的非方形格口，九宫格在纵向居中，第九格中心约 (47.5,57.5)。
      sample.dpi = 120;
      sample.layout.icon.right = sample.layout.icon.left + 60;
      sample.layout.icon.bottom = sample.layout.icon.top + 80;
      sample.items[8].iconPng.clear();
      RenderSurface compact;
      const bool compactOk = renderer.Render(sample, &compact);
      sample.items.resize(9);
      const int cx = want.left + 47, cy = want.top + 57;
      gate.Check(L"P3 125% 非方形格口角标与第九格对齐",
            compactOk && renderer.Render(sample, &blank) &&
            MeanLuma(compact, cx - 4, cy - 4, cx + 5, cy + 5) >
                MeanLuma(blank, cx - 4, cy - 4, cx + 5, cy + 5) + 30, L"");
      if (compactOk) Renderer::SavePng(dir + L"\\P3-compact.png", compact);
      // 2026-12-29：收起态 3×3 异形留白图标视觉边界归一化回归断言
      {
        const std::wstring padPath = dir + L"\\padded-icon.png";
        RenderSurface padIcon;
        padIcon.w = 64;
        padIcon.h = 64;
        padIcon.bgra.assign(64u * 64u * 4u, 0);
        // 仅在中心 28×28（占比 44%）绘制高饱和橙红方块，四周留透明边距
        for (int y = 18; y < 46; ++y) {
          for (int x = 18; x < 46; ++x) {
            const size_t idx = ((size_t)y * 64u + (size_t)x) * 4u;
            padIcon.bgra[idx + 0] = 20;
            padIcon.bgra[idx + 1] = 110;
            padIcon.bgra[idx + 2] = 250;
            padIcon.bgra[idx + 3] = 255;
          }
        }
        const bool savedPad = Renderer::SavePng(padPath, padIcon);
        RenderInput normIn = in;
        normIn.items.resize(1);
        normIn.items[0].iconPng = padPath;
        RenderSurface normOut;
        const bool okNorm = savedPad && renderer.Render(normIn, &normOut);
        // 第 0 格位于 [want.left+8, want.left+32] × [want.top+8, want.top+32]（24×24px）
        // 未归一化时 44% 边长仅约 10.5×10.5 ≈ 110 饱和像素；归一化（1.35×）后边长约 14×14 ≥ 145 像素
        const int satCell0 = okNorm ? CountSaturated(normOut, want.left + 8, want.top + 8,
                                                     want.left + 32, want.top + 32, 60)
                                    : 0;
        gate.Check(L"收起态 3×3 异形图标视觉归一化（有效着色像素 ≥140 且无越界）",
                   okNorm && satCell0 >= 140,
                   L"satCell0=" + std::to_wstring(satCell0));
      }
      // ---- D66（2026-10-22）：收起块必须是**玻璃**，不能退回"不透明瓦片" ----
      //   用户实测（截图）：「展开是透明玻璃，收起后整块变成不透明、变黑」。
      //   机理：收起端原来画的是预热 blur 背板 + Rgba(16,17,22,.24→.10) 深色渐变 + 白纱，
      //   与面板的 ComposeGlass 不是同一种材质 ⇒ p≥0.999 切静止路径时整套互换。
      //   判据用**区间**（两侧都要判）：
      //     · 下限：必须"看得出是一个块"（不是全透的空框）；
      //     · 上限：必须"透得过去"（旧路径在没有背板时接近全透、有背板时接近全不透，
      //       而玻璃的 alpha 落在 ~0.5 这一档）。
      //   ⚠ 量的是**块的上半部**（避开下方标签），且只统计 a>8 的像素。
      {
        const int ax = want.left + 6, ay = want.top + 6;
        const int aw = (want.right - want.left) - 12;
        const int ah = (int)((double)(want.bottom - want.top) * 0.55);
        long long sum = 0;
        int cnt = 0;
        for (int y = ay; y < ay + ah && y < s.h; ++y) {
          for (int x = ax; x < ax + aw && x < s.w; ++x) {
            const int a = s.bgra[((size_t)y * (size_t)s.w + (size_t)x) * 4 + 3];
            if (a > 8) {
              sum += a;
              ++cnt;
            }
          }
        }
        const double ma = (cnt > 0) ? (double)sum / (double)cnt : 0.0;
        gate.Check(L"D66 收起块是玻璃（内部平均 alpha 落在 110–230，既非「全透」也非「不透明瓦片」）",
              cnt > 200 && ma >= 110.0 && ma <= 230.0,
              L"平均 alpha=" + std::to_wstring((int)(ma + 0.5)) + L" 采样=" +
                  std::to_wstring(cnt) +
                  L"（上限 230：旧叠层实测 ≈245 = 不透明；下限 110：不许退化成空框）");
      }
    }
  }
}

}  // namespace mf::probe::render
