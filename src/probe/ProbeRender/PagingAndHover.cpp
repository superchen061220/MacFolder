#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"
#include <algorithm>
#include <cmath>

namespace mf::probe::render {
void Cases::Subpixel() {
  // ================= D59：亚像素内容几何（§57.3 整数台阶） =================
  //  为什么必须有一条**像素级**证据（而不是只看几何函数）：
  //    几何层断言只能证明"算出来的矩形是小数"，证明不了"这零点几像素真的画到屏幕上"——
  //    若渲染器仍按整数视口作图（例如 viewportF 没被读取），几何断言会全绿而观感依旧发涩
  //    （本项目反复踩过的"夹具与被测对象分叉"，KI-088/KI-102 同族）。
  //  判据（双向）：
  //    ① 同一份输入渲染两遍 ⇒ **逐字节相同**（确定性；否则下面的差值没有意义）；
  //    ② 只让 viewportF 的边长差 0.4px（窗口/位图尺寸完全相同）⇒ 像素**必须**不同；
  //    ③ 反向：清掉 viewportF（退回整数视口）后，两次"差 0.4px 的意图"无法表达 ⇒ 逐字节相同。
  gate.Row(L"\n## D59 亚像素内容几何（窗口取整、内容小数）");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(anchor.left, anchor.top, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);
    gate.Check(L"D59 布局有效", lay.ok, L"ok=" + std::to_wstring(lay.ok ? 1 : 0));

    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    base.collapsed = false;
    base.expandProgress = 0.9;                 // 落在形变单趟区间 (0.02, 0.999)
    base.viewportOverride = lay.widget;        // 窗口 = 整数包围盒（位图尺寸由它决定）
    base.morphBlockRect = lay.collapsedWidgetRect;
    for (int i = 0; i < 9 && i < (int)icons.size(); ++i) {
      RenderItem it;
      it.name = icons[(size_t)i].name;
      it.iconPng = icons[(size_t)i].png;
      it.missing = icons[(size_t)i].missing;
      base.items.push_back(it);
    }
    // 两个"只差 0.4px"的视口（**不取整**，正是 D59 要做的事）
    const float k = 0.4f;
    RenderInput a = base;
    a.viewportF = mf::FloatRect{(float)lay.widget.left + k, (float)lay.widget.top + k,
                                (float)lay.widget.right - k, (float)lay.widget.bottom - k};
    RenderInput b = base;
    b.viewportF = mf::FloatRect{(float)lay.widget.left + 2.0f * k, (float)lay.widget.top + 2.0f * k,
                                (float)lay.widget.right - 2.0f * k, (float)lay.widget.bottom - 2.0f * k};

    RenderSurface sa, sa2, sb, sNoF1, sNoF2;
    const bool okA = renderer.Render(a, &sa);
    const bool okA2 = renderer.Render(a, &sa2);
    const bool okB = okA ? renderer.Render(b, &sb) : false;
    RenderInput c = base, d = base;            // 反向：不带 viewportF
    c.viewportF = mf::FloatRect{};
    d.viewportF = mf::FloatRect{};
    const bool okC = renderer.Render(c, &sNoF1);
    const bool okD = okC ? renderer.Render(d, &sNoF2) : false;

    auto diffCount = [](const RenderSurface& x, const RenderSurface& y) -> long long {
      if (x.w != y.w || x.h != y.h || x.bgra.size() != y.bgra.size()) return -1;
      long long n = 0;
      for (size_t i = 0; i + 3 < x.bgra.size(); i += 4) {
        if (x.bgra[i] != y.bgra[i] || x.bgra[i + 1] != y.bgra[i + 1] ||
            x.bgra[i + 2] != y.bgra[i + 2] || x.bgra[i + 3] != y.bgra[i + 3]) {
          ++n;
        }
      }
      return n;
    };
    const long long det = (okA && okA2) ? diffCount(sa, sa2) : -2;
    const long long sub = (okA && okB) ? diffCount(sa, sb) : -2;
    const long long ctl = (okC && okD) ? diffCount(sNoF1, sNoF2) : -2;
    gate.Row(L"     画布 " + std::to_wstring(sa.w) + L"x" + std::to_wstring(sa.h) +
        L" · 同输入两遍差异=" + std::to_wstring(det) + L" · 视口差 0.4px 差异=" +
        std::to_wstring(sub) + L" · 清掉 viewportF 后差异=" + std::to_wstring(ctl));
    gate.Check(L"D59 渲染确定性：同一输入两遍逐字节相同", det == 0,
          L"差异像素=" + std::to_wstring(det) + L"（非 0 ⇒ 下面那条差值不可归因）");
    gate.Check(L"D59 亚像素生效：只把浮点视口缩小 0.4px ⇒ 画面必须变化（≥100 像素）", sub >= 100,
          L"差异像素=" + std::to_wstring(sub) + L"（=0 说明渲染器没读 viewportF，"
              L"几何断言会全绿而屏幕上是整数台阶）");
    gate.Check(L"D59 反向：清掉 viewportF 后（退回整数视口）两帧逐字节相同", ctl == 0,
          L"差异像素=" + std::to_wstring(ctl) + L"（>0 说明差异另有来源，本条判据不成立）");
  }
}

void Cases::PagingAndHover() {
  // ================= B7b-2：分页圆点 + 悬停高光 =================
  //   两件事都曾被"算出来但没画"或"字段预留但没人填"：
  //     · `LayoutEngine` 从 v1 起就算 `dotCenters`，渲染器**一次都没画过** ⇒ 满员时看不出还有第 2 页；
  //     · `RenderInput::hoverIndex` 长期是注释里的"预留（B7b 悬停）；本切片忽略"。
  //   判据都要求**几何**对上（不只是"多了点像素"），否则"画在错误位置"也会绿。
  gate.Row(L"\n## B7b-2 分页圆点与悬停");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 20;                 // 20 项 / 每页 9 ⇒ 3 页（dotsVisible 才会为真）
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    li.currentPage = 0;
    const LayoutResult lay0 = LayoutEngine::Compute(li);
    li.currentPage = 1;
    const LayoutResult lay1 = LayoutEngine::Compute(li);
    gate.Check(L"B7b-2 20 项 ⇒ 3 页且圆点可见",
          lay0.ok && lay0.pageCount == 3 && lay0.dotsVisible && lay0.dotCount == 3,
          L"pageCount=" + std::to_wstring(lay0.pageCount) +
              L" dots=" + std::to_wstring(lay0.dotCount));

    auto build = [&](const LayoutResult& lay) {
      RenderInput in;
      in.layout = lay;
      in.dpi = 96;
      in.collapsed = false;
      in.expandProgress = 1.0;
      in.viewportOverride = lay.widget;
      for (int i = 0; i < lay.itemsOnPage && i < (int)icons.size(); ++i) {
        RenderItem it;
        it.name = icons[(size_t)i].name;
        it.iconPng = icons[(size_t)i].png;
        it.missing = icons[(size_t)i].missing;
        in.items.push_back(it);
      }
      return in;
    };

    RenderSurface s0, s1;
    const bool ok0 = renderer.Render(build(lay0), &s0);
    const bool ok1 = ok0 ? renderer.Render(build(lay1), &s1) : false;
    gate.Check(L"B7b-2 两页均已出图", ok1, L"");

    // 圆点带 = 面板底部 18 DIP 区域（区域高 18 / bottom 2，见 UI-v8 §5）
    // 圆点带 = **真实的下留白**（M 高）。B7b-2 起圆点就画在这条留白里
    //   （正方形面板没有 UI-v8 那条 18 DIP 圆点带 —— 见 LayoutEngine 的同名注释）。
    const int bandTop = (int)lay0.panel.bottom - lay0.cellMarginYPx;
    // ⚠ 全程在位图坐标里扫描：`panel` 是**屏幕坐标**，而 `RenderSurface` 是窗口位图。
    //   第一版把两者混在一个循环里（`y < s.h` 却拿屏幕 y 起步）⇒ 一个像素都没扫到、
    //   最亮点返回 (-1,-1)，三条断言当场假红。坐标空间必须显式换算一次。
    const int bandX0 = (int)lay0.panel.left - (int)lay0.widget.left;
    const int bandX1 = (int)lay0.panel.right - (int)lay0.widget.left;
    const int bandY0 = std::max(0, bandTop - (int)lay0.widget.top);
    double lastLum = -1.0;   // 最亮点的亮度（破坏模式实测：没有圆点时最亮点只有玻璃边 ~150）
    auto brightestInDotBand = [&](const RenderSurface& s) -> POINT {
      POINT best{-1, -1};
      double bestLum = -1.0;
      for (int y = bandY0; y < s.h; ++y) {
        for (int x = bandX0; x < std::min(s.w, bandX1); ++x) {
          const uint8_t* p = s.Px(x, y);
          const double lum = 0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2];
          if (lum > bestLum) {
            bestLum = lum;
            best = POINT{x, y};
          }
        }
      }
      lastLum = bestLum;
      return best;
    };
    const POINT b0 = brightestInDotBand(s0);
    const POINT b1 = brightestInDotBand(s1);
    // 位图坐标 = 屏幕坐标 − 窗口原点
    const int want0x = (int)lay0.dotCenters[0].x - (int)lay0.widget.left;
    const int want1x = (int)lay1.dotCenters[1].x - (int)lay1.widget.left;
    const int wantY = (int)lay0.dotCenters[0].y - (int)lay0.widget.top;
    gate.Row(L"     第 0 页最亮点=(" + std::to_wstring(b0.x) + L"," + std::to_wstring(b0.y) +
        L") 期望 x=" + std::to_wstring(want0x) + L"," + std::to_wstring(wantY) +
        L" · 第 1 页最亮点=(" + std::to_wstring(b1.x) + L"," + std::to_wstring(b1.y) +
        L") 期望 x=" + std::to_wstring(want1x));
    gate.Check(L"B7b-2 第 0 页：活动圆点画在 dotCenters[0]（x 误差 ≤3px）",
          b0.x >= 0 && std::abs(b0.x - want0x) <= 3, L"x=" + std::to_wstring(b0.x));
    gate.Check(L"B7b-2 第 1 页：活动圆点移到 dotCenters[1]（x 误差 ≤3px）",
          b1.x >= 0 && std::abs(b1.x - want1x) <= 3, L"x=" + std::to_wstring(b1.x));
    // 光有 y 位置不够：破坏模式实测"不画圆点"时，带里最亮的仍是玻璃边（y 恰好也落在 ±3 内）⇒ 假绿。
    //   再加一条亮度判据：活动圆点是 .90 白，玻璃边远达不到 200。
    gate.Check(L"B7b-2 圆点画在 dotCenters 的 y 上（误差 ≤3px）且足够亮（>200）",
          b0.y >= 0 && std::abs(b0.y - wantY) <= 3 && lastLum > 200.0,
          L"y=" + std::to_wstring(b0.y) + L" lum=" + std::to_wstring((int)lastLum));

    // ---- 悬停：只翻 hoverIndex，高光必须出现在**该格**内，且不许溢出到别的格 ----
    RenderInput plain = build(lay0);
    RenderInput hover = build(lay0);
    hover.hoverIndex = 4;                 // 中间格，四周都有邻居，最容易看出越界
    RenderSurface sp, sh;
    const bool okp = ok0 && renderer.Render(plain, &sp);
    const bool okh = okp && renderer.Render(hover, &sh);
    gate.Check(L"B7b-2 悬停两帧均已出图", okh, L"");
    long long diffInside = 0, diffOutside = 0;
    const RECT c4 = lay0.cells[4];
    if (okh && sp.w == sh.w && sp.h == sh.h) {
      for (size_t i = 0; i + 3 < sp.bgra.size(); i += 4) {
        const int px = (int)(i / 4) % sp.w + lay0.widget.left;
        const int py = (int)(i / 4) / sp.w + lay0.widget.top;
        const bool same = sp.bgra[i] == sh.bgra[i] && sp.bgra[i + 1] == sh.bgra[i + 1] &&
                          sp.bgra[i + 2] == sh.bgra[i + 2] && sp.bgra[i + 3] == sh.bgra[i + 3];
        if (same) continue;
        if (px >= c4.left - 1 && px <= c4.right + 1 && py >= c4.top - 1 && py <= c4.bottom + 1) {
          ++diffInside;
        } else {
          ++diffOutside;
        }
      }
    }
    gate.Row(L"     悬停格内差异=" + std::to_wstring(diffInside) + L" 格外交差异=" +
        std::to_wstring(diffOutside));
    gate.Check(L"B7b-2 悬停高光必须画出来（格内差异 ≥500 像素）", diffInside >= 500,
          L"n=" + std::to_wstring(diffInside));
    gate.Check(L"B7b-2 悬停高光不许溢出到其它格（格外交差异 ≤2）", diffOutside <= 2,
          L"n=" + std::to_wstring(diffOutside));

    // ---- 2026-12-29：苹果原生微交互（悬停渐入中间态 / 按压轻缩 / 分页点平滑淡入）----
    {
      RenderInput hoverMid = hover;
      hoverMid.hoverAlpha = 0.45f;
      RenderSurface shMid;
      const bool okMid = okh && renderer.Render(hoverMid, &shMid);
      long long diffMidIn = 0, diffMidOut = 0, diffMidVsFull = 0;
      if (okMid && sp.w == shMid.w && sp.h == shMid.h) {
        for (size_t i = 0; i + 3 < sp.bgra.size(); i += 4) {
          const int px = (int)(i / 4) % sp.w + lay0.widget.left;
          const int py = (int)(i / 4) / sp.w + lay0.widget.top;
          const bool sameP = sp.bgra[i] == shMid.bgra[i] && sp.bgra[i + 1] == shMid.bgra[i + 1] &&
                             sp.bgra[i + 2] == shMid.bgra[i + 2] && sp.bgra[i + 3] == shMid.bgra[i + 3];
          const bool sameF = sh.bgra[i] == shMid.bgra[i] && sh.bgra[i + 1] == shMid.bgra[i + 1] &&
                             sh.bgra[i + 2] == shMid.bgra[i + 2] && sh.bgra[i + 3] == shMid.bgra[i + 3];
          if (!sameF) ++diffMidVsFull;
          if (sameP) continue;
          if (px >= c4.left - 1 && px <= c4.right + 1 && py >= c4.top - 1 && py <= c4.bottom + 1) {
            ++diffMidIn;
          } else {
            ++diffMidOut;
          }
        }
      }
      gate.Check(L"悬停渐入：hoverAlpha=0.45 呈现中间态且不越格（in≥300, vsFull≥200, out≤2）",
                 okMid && diffMidIn >= 300 && diffMidVsFull >= 200 && diffMidOut <= 2,
                 L"in=" + std::to_wstring(diffMidIn) + L" vsFull=" + std::to_wstring(diffMidVsFull) +
                     L" out=" + std::to_wstring(diffMidOut));

      RenderInput pressScaled = build(lay0);
      pressScaled.pressIndex = 4;
      pressScaled.pressAnimIndex = 4;
      pressScaled.pressScale = 0.94f;
      RenderSurface sPress;
      const bool okPr = okp && renderer.Render(pressScaled, &sPress);
      long long diffPrIn = 0, diffPrOut = 0;
      if (okPr && sp.w == sPress.w && sp.h == sPress.h) {
        for (size_t i = 0; i + 3 < sp.bgra.size(); i += 4) {
          const int px = (int)(i / 4) % sp.w + lay0.widget.left;
          const int py = (int)(i / 4) / sp.w + lay0.widget.top;
          const bool same = sp.bgra[i] == sPress.bgra[i] && sp.bgra[i + 1] == sPress.bgra[i + 1] &&
                            sp.bgra[i + 2] == sPress.bgra[i + 2] && sp.bgra[i + 3] == sPress.bgra[i + 3];
          if (same) continue;
          if (px >= c4.left - 1 && px <= c4.right + 1 && py >= c4.top - 1 && py <= c4.bottom + 1) {
            ++diffPrIn;
          } else {
            ++diffPrOut;
          }
        }
      }
      gate.Check(L"按压微缩：pressScale=0.94 格内清晰反馈且严格裁剪在格内（in≥500, out≤2）",
                 okPr && diffPrIn >= 500 && diffPrOut <= 2,
                 L"in=" + std::to_wstring(diffPrIn) + L" out=" + std::to_wstring(diffPrOut));

      RenderInput dotFadeIn = build(lay0);
      dotFadeIn.expandProgress = 0.85;
      RenderSurface sDotMid;
      const bool okDm = ok0 && renderer.Render(dotFadeIn, &sDotMid);
      double lumMid = 0.0;
      if (okDm) {
        const int y0 = std::max(0, wantY - 8);
        const int y1 = std::min(sDotMid.h, wantY + 8);
        for (int y = y0; y < y1; ++y) {
          for (int x = std::max(0, want0x - 8); x < std::min(sDotMid.w, want0x + 8); ++x) {
            const uint8_t* p = sDotMid.Px(x, y);
            const double l = 0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2];
            if (l > lumMid) lumMid = l;
          }
        }
      }
      gate.Check(L"分页点渐现：expandProgress=0.85 时已可见淡入（80 < lum < lastLum）",
                 okDm && lumMid > 80.0 && lumMid < lastLum,
                 L"lumMid=" + std::to_wstring((int)lumMid) + L" lumFull=" + std::to_wstring((int)lastLum));
    }

    // ---- F7（B7b-3）：运行中指示点（深色档 #0a84ff）----
    //   只数"该格内接近 #0a84ff 的不透明像素"：0 个 = 没画；≥6 = 画了（4px 直径的圆约 12 像素）。
    RenderInput idle = build(lay0), run = build(lay0);
    if (!run.items.empty()) run.items[0].running = true;
    RenderSurface si, sr;
    const bool oki = ok0 && renderer.Render(idle, &si);
    const bool okr = oki && renderer.Render(run, &sr);
    gate.Check(L"F7 两帧均已出图", okr, L"");
    {
      const RECT c0 = lay0.cells[0];
      const int ax0 = (int)c0.left - (int)lay0.widget.left;
      const int ax1 = (int)c0.right - (int)lay0.widget.left;
      const int ay0 = (int)c0.top - (int)lay0.widget.top;
      const int ay1 = (int)c0.bottom - (int)lay0.widget.top;
      // tol 32：4 DIP 直径的小点，抗锯齿边缘本来就不是纯色；判据的鉴别力来自 idle 恒 0。
      const int azureIdle = CountNearColor(si, ax0, ay0, ax1, ay1, 10, 132, 255, 32);
      const int azureRun = CountNearColor(sr, ax0, ay0, ax1, ay1, 10, 132, 255, 32);
      gate.Row(L"     运行指示点：idle=" + std::to_wstring(azureIdle) + L" run=" +
          std::to_wstring(azureRun));
      gate.Check(L"F7 running=false ⇒ 格内没有蓝色指示点", azureIdle == 0,
            L"n=" + std::to_wstring(azureIdle));
      gate.Check(L"F7 running=true ⇒ 格内出现蓝色指示点（≥5 像素）", azureRun >= 5,
            L"n=" + std::to_wstring(azureRun));
      const std::wstring pf1 = dir + L"\\B7b3-f7-running-idle.png";
      const std::wstring pf2 = dir + L"\\B7b3-f7-running-on.png";
      gate.Check(L"F7 对照图已写出", Renderer::SavePng(pf1, si) && Renderer::SavePng(pf2, sr), pf2);
    }

    // ---- 2026-11-30（P1-B）：形变帧**不许**画空态占位 ----
    //   判据不依赖容器几何：同一形变帧只翻 `layout.empty` 一个输入，两帧必须**逐字节相同**。
    //   根因：形变单趟把交给 RenderPass 的 `expandProgress` 硬写成 1.0，而空态闸门原先只看
    //   `layout.empty`（**终态**属性，形变全程恒真）⇒ 虚线框 + 两行文案按终态面板坐标
    //   （还叠了一层 `vt` 视口偏移）画在还没长大的容器外面，等玻璃长过来才被盖住。
    //   ⚠ 同一个坑对分页圆点也成立，但圆点加 `vt` 后必然越过画布下沿、被位图裁掉 —— 本夹具
    //     量不出差别（实测差异恒 0），所以**不写成断言**（否则是假绿）。圆点的 `!morphHere`
    //     仍照加：同一口径，且避免"以后画布一改大就浮出来"。
    {
      const RECT blk = lay0.collapsedWidgetRect;
      const RECT pnl = lay0.panel;
      // 夹具与产品口径一致（KI-290 固定画布）：`viewportOverride` = 两端并集 + 留边距，
      //   `viewportF` = 本帧动画矩形（这里取两端中点）。若两者都取中点矩形，画布只有半个
      //   面板大 ⇒ 面板坐标上的装饰全落在位图外被裁掉，判据恒绿。
      RECT canvas{pnl.left, pnl.top, pnl.right, pnl.bottom};
      canvas.left = (std::min)(canvas.left, blk.left);
      canvas.top = (std::min)(canvas.top, blk.top);
      canvas.right = (std::max)(canvas.right, blk.right);
      canvas.bottom = (std::max)(canvas.bottom, blk.bottom);
      InflateRect(&canvas, 40, 40);   // 模拟外投影留边距（InflateByShadow）
      RECT vp{blk.left + (pnl.left - blk.left) / 2, blk.top + (pnl.top - blk.top) / 2,
              blk.right + (pnl.right - blk.right) / 2, blk.bottom + (pnl.bottom - blk.bottom) / 2};
      if (vp.right <= vp.left || vp.bottom <= vp.top) vp = pnl;
      auto morphInput = [&](bool empty) {
        RenderInput m = build(lay0);
        m.expandProgress = 0.5;          // 落在形变单趟区间 (0.02, 0.999)
        m.viewportOverride = canvas;
        m.viewportF = mf::FloatRect{(float)vp.left, (float)vp.top, (float)vp.right,
                                    (float)vp.bottom};
        m.morphBlockRect = blk;
        m.layout.empty = empty;
        return m;
      };
      RenderSurface sA, sB;
      const bool okA2 = renderer.Render(morphInput(false), &sA);
      const bool okB2 = okA2 && renderer.Render(morphInput(true), &sB);
      gate.Check(L"形变帧：两张对照图均已出图", okB2, L"");
      auto sameBytes = [](const RenderSurface& x, const RenderSurface& y) -> long long {
        if (x.w != y.w || x.h != y.h || x.bgra.size() != y.bgra.size()) return -1;
        long long d = 0;
        for (size_t i = 0; i + 3 < x.bgra.size(); i += 4) {
          if (x.bgra[i] != y.bgra[i] || x.bgra[i + 1] != y.bgra[i + 1] ||
              x.bgra[i + 2] != y.bgra[i + 2] || x.bgra[i + 3] != y.bgra[i + 3]) ++d;
        }
        return d;
      };
      const long long dEmpty = okB2 ? sameBytes(sA, sB) : -1;
      gate.Row(L"     形变帧：翻 empty 差异=" + std::to_wstring(dEmpty));
      gate.Check(L"形变期不画空态占位（翻 empty 后逐字节相同）", dEmpty == 0,
            L"差异=" + std::to_wstring(dEmpty) + L"（>0 ⇒ 虚线框/文案浮在还没长大的容器外）");
    }

    const std::wstring pv = dir + L"\\B7b2-dots-page0.png";
    const std::wstring pv1 = dir + L"\\B7b2-dots-page1.png";
    const std::wstring pv2 = dir + L"\\B7b2-hover-cell4.png";
    gate.Check(L"B7b-2 圆点/悬停对照图已写出",
          Renderer::SavePng(pv, s0) && Renderer::SavePng(pv1, s1) && Renderer::SavePng(pv2, sh),
          pv2);
  }
}
}  // namespace mf::probe::render
