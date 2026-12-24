#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"
#include <algorithm>
#include <cmath>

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
        } else {
          gate.Check(L"B7a-2 背板：形变期渲染成功", false, L"");
        }
      }
    }
  }
}

}  // namespace mf::probe::render
