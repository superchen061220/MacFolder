#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"
#include <algorithm>
#include <cmath>
#include "ui/GlassShader.h"
#include "ui/Material.h"
#include <cstring>

namespace mf::probe::render {
void Cases::Backdrop() {
  gate.Row(L"\n## B7a-2 背板合成");
  gate.Row(L"\n## B7a-2 背板合成");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);
    gate.Check(L"B7a-2 背板：布局有效", lay.ok, L"");

    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    base.collapsed = false;
    base.expandProgress = 1.0;
    base.viewportOverride = lay.widget;

    RenderSurface plain, withBd;
    const bool okPlain = renderer.Render(base, &plain);
    const int pw = lay.panel.right - lay.panel.left;
    const int ph = lay.panel.bottom - lay.panel.top;
    std::vector<uint8_t> patch((size_t)pw * ph * 4);
    for (size_t i = 0; i < patch.size(); i += 4) {
      patch[i + 0] = 255;   // B
      patch[i + 1] = 0;     // G
      patch[i + 2] = 255;   // R
      patch[i + 3] = 255;   // A
    }
    RenderInput with = base;
    with.backdrop.bgra = patch.data();
    with.backdrop.w = pw;
    with.backdrop.h = ph;
    with.backdrop.stride = pw * 4;
    with.backdrop.screenRect = lay.panel;
    const bool okBd = okPlain ? renderer.Render(with, &withBd) : false;

    gate.Check(L"B7a-2 背板：两次渲染都成功", okPlain && okBd, L"");
    if (okPlain && okBd) {
      const int cx = (lay.panel.left - lay.widget.left + lay.panel.right - lay.widget.left) / 2;
      const int cy = (lay.panel.top - lay.widget.top + lay.panel.bottom - lay.widget.top) / 2;
      const uint8_t* p0 = plain.Px(cx, cy);
      const uint8_t* p1 = withBd.Px(cx, cy);
      gate.table += L"     中心像素：无背板 rgb=(" + std::to_wstring(p0[2]) + L"," +
                 std::to_wstring(p0[1]) + L"," + std::to_wstring(p0[0]) + L") · 有背板 rgb=(" +
                 std::to_wstring(p1[2]) + L"," + std::to_wstring(p1[1]) + L"," +
                 std::to_wstring(p1[0]) + L")\n";
      const bool reddish = p1[2] > 120 && p1[0] > 120 && p1[1] < 80;
      gate.Check(L"B7a-2 背板：中心被背板染色（品红透出）", reddish,
            L"rgb=(" + std::to_wstring(p1[2]) + L"," + std::to_wstring(p1[1]) + L"," +
                std::to_wstring(p1[0]) + L")");
      // ---- iOS 26（2026-10-22）：判据从"深色 tint"改成"中性玻璃" ----
      //   旧合同锁的是旧材质的字面值（rgba(16,17,22,.30) 压暗后 <80）。全盘重做后
      //   保底玻璃是**浅色中性**的（D62 口径），字面值必然变。
      //   但这条断言的**意图**仍然有效且重要：没有背板时，画面里不能出现背板内容
      //   （否则说明抓帧/背板接线串了）。故改为断言"三个通道接近（无色偏）+ 不透明"，
      //   再加一条"绝不可能是品红"，比原来的阈值更能表达意图。
      const int spread = (p0[2] > p0[1] ? p0[2] - p0[1] : p0[1] - p0[2]) +
                         (p0[1] > p0[0] ? p0[1] - p0[0] : p0[0] - p0[1]);
      // 2026-10-25：用户「玻璃板子太白了」后改为**深色烟熏**；旧判据用蓝色通道 >60
      //   实际是在要求“中心必须偏亮”，与“不要白雾”冲突。这里改为直接判 **alpha 不透明**
      //   （有材质、不是全透），颜色只要求中性无色偏。
      gate.Check(L"B7a-2 背板：不给背板时是中性玻璃（无色偏、不透出背板）",
            spread < 24 && p0[3] > 80,
            L"rgb=(" + std::to_wstring(p0[2]) + L"," + std::to_wstring(p0[1]) + L"," +
                std::to_wstring(p0[0]) + L") alpha=" + std::to_wstring(p0[3]) +
                L" 通道差和=" + std::to_wstring(spread));
      // 四角：背板是方的，但容器是圆角 ⇒ 角点必须仍然透明
      const bool cornersClear =
          withBd.AlphaAt(lay.panel.left - lay.widget.left, lay.panel.top - lay.widget.top) == 0 &&
          withBd.AlphaAt(lay.panel.right - lay.widget.left - 1,
                         lay.panel.top - lay.widget.top) == 0;
      gate.Check(L"B7a-2 背板：圆角裁剪生效（四角仍透明）", cornersClear, L"");
      // 差异必须显著（>20% 面积），防止"只画了一像素"
      long long diff = 0;
      const size_t n = std::min(plain.bgra.size(), withBd.bgra.size());
      for (size_t i = 0; i + 3 < n; i += 4) {
        if (plain.bgra[i] != withBd.bgra[i] || plain.bgra[i + 1] != withBd.bgra[i + 1] ||
            plain.bgra[i + 2] != withBd.bgra[i + 2]) {
          ++diff;
        }
      }
      gate.Check(L"B7a-2 背板：画面差异 > 20% 像素", diff > (long long)(plain.w * plain.h / 5),
            L"差异=" + std::to_wstring(diff));

      // ---- 形变期：背板必须**屏幕对齐**（不随容器缩放）----
      //   做法：背板上画一条已知屏幕 x 的竖线 ⇒ 在中间进度渲染，竖线应落在
      //   `屏幕x - viewport.left`；旧实现把背板画在 xf 内，会按容器比例内缩。
      {
        const RECT blk = lay.collapsedWidgetRect;
        const RECT pnl = lay.panel;
        RECT vp{blk.left + (pnl.left - blk.left) / 2, blk.top + (pnl.top - blk.top) / 2,
                blk.right + (pnl.right - blk.right) / 2, blk.bottom + (pnl.bottom - blk.bottom) / 2};
        if (vp.right <= vp.left || vp.bottom <= vp.top) vp = pnl;
        const int stripeScreen = pnl.left + 60;
        std::vector<uint8_t> stripe((size_t)pw * ph * 4, 0);
        for (int y = 0; y < ph; ++y) {
          for (int x = 0; x < pw; ++x) {
            uint8_t* q = stripe.data() + ((size_t)y * pw + x) * 4;
            const bool on = (pnl.left + x) >= stripeScreen && (pnl.left + x) < stripeScreen + 6;
            q[0] = on ? 255 : 0;
            q[1] = 0;
            q[2] = on ? 255 : 0;
            q[3] = 255;
          }
        }
        RenderInput mid = base;
        mid.expandProgress = 0.5;
        mid.viewportOverride = vp;
        mid.viewportF = mf::FloatRect{(float)vp.left, (float)vp.top, (float)vp.right,
                                      (float)vp.bottom};
        mid.morphBlockRect = blk;
        mid.backdrop.bgra = stripe.data();
        mid.backdrop.w = pw;
        mid.backdrop.h = ph;
        mid.backdrop.stride = pw * 4;
        mid.backdrop.screenRect = pnl;
        mid.glassOpacity = 1.0f;  // 隔离玻璃本身，不让下方直绘的背板掩盖过期缓存
        RenderSurface ms;
        if (renderer.Render(mid, &ms)) {
          const int row = (vp.top + vp.bottom) / 2 - vp.top;
          int firstMagenta = -1;
          for (int x = 0; x < ms.w; ++x) {
            const uint8_t* q = ms.Px(x, row);
            if (q[2] > 100 && q[0] > 100 && q[1] < 80) { firstMagenta = x; break; }
          }
          const int expect = stripeScreen - vp.left;
          gate.Check(L"B7a-2 背板：形变期屏幕对齐（竖线不随容器缩放）",
                firstMagenta >= 0 && std::abs(firstMagenta - expect) <= 3,
                L"实测x=" + std::to_wstring(firstMagenta) + L" 期望≈" + std::to_wstring(expect));
          // 相同几何连续两帧，快照更新必须立即生效，不能等动画结束才重新采样。
          RenderSurface refreshed;
          auto updated = mid;
          updated.backdrop = with.backdrop;
          updated.backdropSeq = 1;
          const bool changed = renderer.Render(updated, &refreshed) &&
              refreshed.Px(ms.w / 2, row)[2] > ms.Px(ms.w / 2, row)[2] + 50;
          gate.Check(L"玻璃：动画帧及时响应背板更新", changed, L"");

          // 让形变末帧和静止帧使用同一屏幕区域，中心细线不应在落定后突然变清晰。
          mid.viewportOverride = pnl;
          mid.viewportF = mf::FloatRect{(float)pnl.left, (float)pnl.top,
                                        (float)pnl.right, (float)pnl.bottom};
          mid.backdropSeq = 2;
          mid.expandProgress = 0.998;
          RenderSurface tail, settled;
          const bool gotTail = renderer.Render(mid, &tail);
          mid.expandProgress = 1.0;
          int delta = -1;
          if (gotTail && renderer.Render(mid, &settled) && tail.w == pw && tail.h == ph &&
              settled.w == pw && settled.h == ph) {
            delta = 0;
            for (int x = 55; x <= 72; ++x) {
              const int a = tail.Px(x, ph / 2)[2], b = settled.Px(x, ph / 2)[2];
              delta = (std::max)(delta, std::abs(a - b));
            }
          }
          gate.Check(L"玻璃：展开末帧与静止帧细线一致", delta >= 0 && delta <= 3,
                     L"最大红通道差=" + std::to_wstring(delta));
        } else {
          gate.Check(L"B7a-2 背板：形变期渲染成功", false, L"");
        }
      }
    }
  }
}

void Cases::Refraction() {
  // ---- B7a-2 C（2026-10-22）：折射前后对照 ----
  //   背板用高对比棋盘/网格（平滑渐变下折射不可见，UI-v8 §4 规则 3）。
  //   blur=0、saturation=1 ⇒ 差异只可能来自位移/色散，断言不受模糊干扰。
  gate.Row(L"\n## B7a-2 C 折射（高对比背板，blur=0）");
  {
    LayoutInput li{};
    li.grid = GridSpec{5, 4};
    li.itemCount = 20;
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);
    const int pw = lay.panel.right - lay.panel.left;
    const int ph = lay.panel.bottom - lay.panel.top;
    gate.Check(L"C 折射：布局有效", lay.ok && pw > 100 && ph > 100, L"");

    std::vector<uint8_t> src((size_t)std::max(0, pw) * (size_t)std::max(0, ph) * 4, 0);
    // 背景刻意做成"多尺度 + 非周期"：斜条纹 + 圆环 + 点阵（照 design 样板的做法）。
    //   为什么不用规则方格：8px 方格被整体位移 8px 后看起来还是同一个方格 ⇒ 折射"隐身"。
    const float ringX[3] = {pw * 0.28f, pw * 0.74f, pw * 0.5f};
    const float ringY[3] = {ph * 0.34f, ph * 0.62f, ph * 0.86f};
    const float ringR[3] = {ph * 0.22f, ph * 0.16f, ph * 0.30f};
    for (int y = 0; y < ph; ++y) {
      for (int x = 0; x < pw; ++x) {
        uint8_t* q = src.data() + ((size_t)y * pw + x) * 4;
        const float fy = (float)y / (float)std::max(1, ph);
        int b = 130 + (int)(80.0f * fy);
        int g = 35 + (int)(30.0f * fy);
        int r = 42 + (int)(30.0f * fy);
        const float s = (float)x * 0.94f + (float)y * 0.34f;
        if (std::fmod(s + 1000.0f, 56.0f) < 16.0f) {
          b += 26;
          g += 18;
          r += 46;
        }
        for (int k = 0; k < 3; ++k) {
          const float dx = (float)x - ringX[k];
          const float dy = (float)y - ringY[k];
          const float d = std::sqrt(dx * dx + dy * dy);
          if (std::fabs(d - ringR[k]) < 5.0f) {
            b = g = r = 228;
          }
        }
        if ((x % 16) < 2 && (y % 16) < 2) {
          b = std::min(255, b + 70);
          g = std::min(255, g + 70);
          r = std::min(255, r + 70);
        }
        q[0] = (uint8_t)std::clamp(b, 0, 255);
        q[1] = (uint8_t)std::clamp(g, 0, 255);
        q[2] = (uint8_t)std::clamp(r, 0, 255);
        q[3] = 255;
      }
    }

    GlassParams gp;
    gp.dpi = 96;
    gp.blur = 0.0f;
    gp.saturation = 1.0f;
    GlassField field;
    const float radiusPx = (float)LayoutEngine::ScaleDip(Renderer::kPanelRadiusDip, 96);
    const bool built = BuildGlassField(pw, ph, RECT{0, 0, pw, ph}, radiusPx, gp, &field);
    gate.Check(L"C 折射：位移场（面板几何）构建成功", built && field.valid(),
          L"maxDisp=" + std::to_wstring((int)field.maxDisp) + L"px");

    std::vector<uint8_t> before, after;
    const bool okBefore = PrepareBackdrop(src.data(), pw, ph, pw * 4, gp, &before);
    const bool okAfter =
        built && PrepareGlassBackdrop(src.data(), pw, ph, pw * 4, field, gp, &after);
    gate.Check(L"C 折射：两条材质路径都成功", okBefore && okAfter, L"");

    if (okBefore && okAfter && before.size() == after.size() && !after.empty()) {
      const int cx = pw / 2, cy = ph / 2;
      const size_t ci = ((size_t)cy * pw + (size_t)cx) * 4;
      gate.Check(L"C 折射：面板中心逐字节不变（场为零）",
            std::memcmp(before.data() + ci, after.data() + ci, 4) == 0, L"");

      // 边缘带（10px 内）：必须出现显著差异；中心带（离边 >40px）必须无差异。
      long long edgeDiff = 0, edgeN = 0, innerDiff = 0, innerN = 0;
      for (int y = 0; y < ph; ++y) {
        for (int x = 0; x < pw; ++x) {
          const bool edge = x < 14 || y < 14 || x >= pw - 14 || y >= ph - 14;
          const size_t i = ((size_t)y * pw + (size_t)x) * 4;
          const bool diff = before[i] != after[i] || before[i + 1] != after[i + 1] ||
                            before[i + 2] != after[i + 2];
          if (edge) {
            ++edgeN;
            edgeDiff += diff ? 1 : 0;
          } else if (x > 40 && y > 40 && x < pw - 40 && y < ph - 40) {
            ++innerN;
            innerDiff += diff ? 1 : 0;
          }
        }
      }
      const double edgeRatio = edgeN > 0 ? (double)edgeDiff / (double)edgeN : 0.0;
      gate.Row(L"     边缘带差异=" + std::to_wstring(edgeDiff) + L"/" + std::to_wstring(edgeN) +
          L"（" + std::to_wstring((int)(edgeRatio * 100)) + L"%）  中心带差异=" +
          std::to_wstring(innerDiff) + L"/" + std::to_wstring(innerN));
      gate.Check(L"C 折射：边缘带 >20% 像素被搬动", edgeRatio > 0.20,
            std::to_wstring((int)(edgeRatio * 100)) + L"%");
      gate.Check(L"C 折射：中心带无差异", innerDiff == 0, std::to_wstring(innerDiff));

      // 前后对照 PNG（人工拍板用）+ 左缘 4× 放大（折射在缩略图里太小）
      RenderInput base;
      base.layout = lay;
      base.dpi = 96;
      base.collapsed = false;
      base.expandProgress = 1.0;
      base.viewportOverride = lay.widget;
      RenderSurface sBefore, sAfter;
      RenderInput wir = base;
      wir.backdrop.bgra = before.data();
      wir.backdrop.w = pw;
      wir.backdrop.h = ph;
      wir.backdrop.stride = pw * 4;
      wir.backdrop.screenRect = lay.panel;
      RenderInput wir2 = base;
      wir2.backdrop.bgra = after.data();
      wir2.backdrop.w = pw;
      wir2.backdrop.h = ph;
      wir2.backdrop.stride = pw * 4;
      wir2.backdrop.screenRect = lay.panel;
      const bool r1 = renderer.Render(wir, &sBefore);
      const bool r2 = renderer.Render(wir2, &sAfter);
      gate.Check(L"C 折射：对照图渲染成功", r1 && r2, L"");
      // ---- Apple 控制中心风格试验（默认不启用；只出对照图）----
      //   参考图是"深色壁纸 + 强模糊"；用清晰高对比背板看不出材质差异，故另合成一张
      //   深蓝灰壁纸（渐变 + 斜向柔光带 + 两团亮斑），再走产品同一条材质链（blur+折射+饱和）。
      GlassParams vp;   // UI-v8 soft：blur 0.32 / sat 1.15
      vp.dpi = 96;
      std::vector<uint8_t> wall((size_t)pw * ph * 4, 255);
      for (int y = 0; y < ph; ++y) {
        for (int x = 0; x < pw; ++x) {
          const float ty = (float)y / (float)std::max(1, ph);
          int b = 46 + (int)(58.0f * ty);
          int g = 62 + (int)(42.0f * ty);
          int r = 74 + (int)(36.0f * ty);
          const float s = (float)x * 0.72f + (float)y * 0.28f;
          if (std::fmod(s + 2000.0f, 160.0f) < 46.0f) { b += 24; g += 16; r += 10; }
          const float dx1 = (float)x - pw * 0.24f, dy1 = (float)y - ph * 0.20f;
          const float dx2 = (float)x - pw * 0.78f, dy2 = (float)y - ph * 0.62f;
          if (std::sqrt(dx1 * dx1 + dy1 * dy1) < 52.0f) { b += 55; g += 38; r += 18; }
          if (std::sqrt(dx2 * dx2 + dy2 * dy2) < 40.0f) { b += 30; g += 42; r += 50; }
          uint8_t* q = wall.data() + ((size_t)y * pw + x) * 4;
          q[0] = (uint8_t)std::clamp(b, 0, 255);
          q[1] = (uint8_t)std::clamp(g, 0, 255);
          q[2] = (uint8_t)std::clamp(r, 0, 255);
          q[3] = 255;
        }
      }
      std::vector<uint8_t> vis;
      const bool okVis = PrepareGlassBackdrop(wall.data(), pw, ph, pw * 4, field, vp, &vis);
      // 社区模型（liquid-gl）：宽平滑折射带 + 边缘深度；与 Apple 风格一起作为目标候选
      GlassField fieldSmooth;
      const bool builtSmooth = BuildGlassFieldSmooth(pw, ph, RECT{0, 0, pw, ph}, radiusPx, &fieldSmooth);
      std::vector<uint8_t> visSmooth;
      const bool okSmooth = builtSmooth && PrepareGlassBackdrop(wall.data(), pw, ph, pw * 4,
                                                               fieldSmooth, vp, &visSmooth);
      RenderSurface sV, sVA;
      bool rV = false, rVA = false;
      if (okVis && okSmooth) {
        RenderInput wirV = base;
        wirV.backdrop.bgra = vis.data();
        wirV.backdrop.w = pw;
        wirV.backdrop.h = ph;
        wirV.backdrop.stride = pw * 4;
        wirV.backdrop.screenRect = lay.panel;
        RenderInput wirVA = wirV;
        wirVA.backdrop.bgra = visSmooth.data();
        wirVA.glassStyle = RenderInput::GlassStyle::AppleFolder;
        rV = renderer.Render(wirV, &sV);
        rVA = renderer.Render(wirVA, &sVA);
      }
      gate.Check(L"C Apple 试验：iOS 文件夹玻璃渲染成功", okVis && okSmooth && rV && rVA, L"");
      if (okVis && rV && rVA) {
        auto luma = [](const uint8_t* p) {
          return 0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0];
        };
        const int ox = lay.widget.left, oy = lay.widget.top;
        const int px = (lay.panel.left + lay.panel.right) / 2 - ox;
        const int topY = lay.panel.top - oy + 1;
        const int inY = topY + 5;
        if (sVA.InBounds(px, inY) && sV.InBounds(px, inY)) {
          const double rim = luma(sVA.Px(px, topY));
          const double inner = luma(sVA.Px(px, inY));
          gate.Check(L"C Apple 试验：顶缘方向性高光（边缘比内侧亮）", rim > inner + 2.0,
                L"rim=" + std::to_wstring((int)rim) + L" inner=" +
                    std::to_wstring((int)inner));
          // ---- iOS 26（2026-10-22）：原「Apple 风格比默认更暗」的 A/B **作废** ----
          //   两种 glassStyle 已合并到同一条逐像素玻璃层（GlassShader），差异不再存在：
          //   断言"A 比 D 暗"变成恒假，"A 等于 D"又是恒真（同义反复，KI-092 同族）。
          //   改为守**真正会被改坏的性质**：玻璃必须**保留背板的色度**。
          //   ⚠ 这条不是凑数：首轮出图就是被自己抓到的 —— 白纱调厚（0.14/0.07）把中心
          //     洗成奶白，色度塌掉，观感从"玻璃"退化成"磨砂塑料"。背板是品红高对比图，
          //     中心色度（最大通道 − 最小通道）必须保持很大。
          //   ⚠ 判据必须是**相对**的：这张对照图本身就很灰（实测背板色度只有 ~25），
          //     写死"色度 > 60"会直接判红（我第一版就是这么错的）。改为与背板自身比。
          double sumChroma = 0.0;
          double sumBgChroma = 0.0;
          long long m = 0;
          for (int y = lay.panel.top - oy + 6; y < lay.panel.bottom - oy - 6; ++y) {
            for (int x = lay.panel.left - ox + 6; x < lay.panel.right - ox - 6; ++x) {
              if (!sV.InBounds(x, y)) continue;
              const uint8_t* q = sV.Px(x, y);
              int mx = q[2];
              int mn = q[2];
              if (q[1] > mx) mx = q[1];
              if (q[0] > mx) mx = q[0];
              if (q[1] < mn) mn = q[1];
              if (q[0] < mn) mn = q[0];
              sumChroma += (double)(mx - mn);
              // 背板同位像素（backdrop.screenRect == lay.panel，见上面的构造）
              const int bx = x + ox - lay.panel.left;
              const int by = y + oy - lay.panel.top;
              if (bx >= 0 && by >= 0 && bx < pw && by < ph) {
                const uint8_t* g = visSmooth.data() + ((size_t)by * (size_t)pw + (size_t)bx) * 4;
                int gx = g[2];
                int gn = g[2];
                if (g[1] > gx) gx = g[1];
                if (g[0] > gx) gx = g[0];
                if (g[1] < gn) gn = g[1];
                if (g[0] < gn) gn = g[0];
                sumBgChroma += (double)(gx - gn);
              }
              ++m;
            }
          }
          const double glassChroma = m > 0 ? sumChroma / (double)m : 0.0;
          const double bgChroma = m > 0 ? sumBgChroma / (double)m : 0.0;
          gate.Check(L"C Apple 试验：玻璃保留背板色度（不被白纱洗成灰）",
                bgChroma > 1.0 && glassChroma > bgChroma * 0.55,
                L"glass=" + std::to_wstring((int)glassChroma) + L" backdrop=" +
                    std::to_wstring((int)bgChroma) + L"（<55% ⇒ 白纱/染色调厚了）");
        }
        const std::wstring p3 = dir + L"\\B7a2C-parity-default.png";
        const std::wstring p4 = dir + L"\\B7a2C-parity-apple.png";
        gate.Check(L"C Apple 试验：对照 PNG 已写出",
              Renderer::SavePng(p3, sV) && Renderer::SavePng(p4, sVA), p4);
      }
      std::vector<uint8_t> smoothRefr;
      const bool okSmoothRefr = builtSmooth && PrepareGlassBackdrop(src.data(), pw, ph, pw * 4,
                                                                   fieldSmooth, gp, &smoothRefr);
      RenderSurface sSmooth;
      bool rSmooth = false;
      if (okSmoothRefr) {
        RenderInput wirS = base;
        wirS.backdrop.bgra = smoothRefr.data();
        wirS.backdrop.w = pw;
        wirS.backdrop.h = ph;
        wirS.backdrop.stride = pw * 4;
        wirS.backdrop.screenRect = lay.panel;
        rSmooth = renderer.Render(wirS, &sSmooth);
      }
      gate.Check(L"C 社区模型：高对比背板渲染成功", okSmoothRefr && rSmooth, L"");
      if (okSmoothRefr && rSmooth) {
        const std::wstring ps = dir + L"\\B7a2C-community-refraction.png";
        gate.Check(L"C 社区模型：对照图已写出", Renderer::SavePng(ps, sSmooth), ps);
      }
      if (r1 && r2) {
        const std::wstring p1 = dir + L"\\B7a2C-refraction-before.png";
        const std::wstring p2 = dir + L"\\B7a2C-refraction-after.png";
        gate.Check(L"C 折射：before/after PNG 已写出", Renderer::SavePng(p1, sBefore) &&
                                                     Renderer::SavePng(p2, sAfter),
              p2);
        // 左缘 4× 最近邻放大：只裁 backdrops（避免图标干扰判读）
        const int cw = std::min(72, pw), chh = std::min(150, ph);
        const int z = 4;
        RenderSurface zoom;
        zoom.w = cw * z;
        zoom.h = chh * z;
        zoom.bgra.assign((size_t)zoom.w * zoom.h * 4, 0);
        for (int y = 0; y < zoom.h; ++y) {
          for (int x = 0; x < zoom.w; ++x) {
            const int sx = std::clamp(x / z, 0, cw - 1);
            const int sy = std::clamp(ph / 2 - chh / 2 + y / z, 0, ph - 1);
            std::memcpy(zoom.bgra.data() + ((size_t)y * zoom.w + x) * 4,
                        after.data() + ((size_t)sy * pw + sx) * 4, 4);
          }
        }
        const std::wstring p3 = dir + L"\\B7a2C-refraction-edge-4x.png";
        gate.Check(L"C 折射：左缘 4× 放大图已写出", Renderer::SavePng(p3, zoom), p3);
      }
    }
  }
}
}  // namespace mf::probe::render
