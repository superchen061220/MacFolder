#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"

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

}  // namespace mf::probe::render
