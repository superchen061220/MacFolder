#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include <algorithm>
#include <cmath>

namespace mf::probe {
void WidgetCases::TextAndCollapse(std::span<const WidgetSource> srcs) {
  // ================= ⑦d D32 方形口径：长名称**不得越出格子底边**（判断性断言）=================
  //  为什么必须验这一条（方形口径的真实代价，本轮实测抓出）：
  //    · 桌面纵向格步 128 里那 33px 就是**给名称行**的；改方形后格高 = min(95,128) = 95，
  //      而"图标偏移 7 + 图标 60 + 间隙 5 + 名称两行 35" = 107 > 95
  //      ⇒ 用**两行**名字时**必然越过格底、压到下一行**（修复前实测：8/9 个格子各溢出约 230
  //        个文字像素、合计 1827）。
  //    · 修法（Renderer::NameLineCapacity）：按**真实格高**算能放几行 —— 方形格只放得下 1 行，
  //      于是名称降为单行末尾省略号；格高足够（非方形口径）时仍是 2 行，行为不变。
  //  判据：**超长名字**下，每个格子"格底以下 10px"带内的文字像素必须为 0。
  //  ⚠ 用超长名字是刻意的：只用短名会得出"没问题"的假结论（弱夹具测不到被测风险 —— KI-105 同族）。
  //  双向证明：把 NameLineCapacity 的返回硬写成 2（即回到"总是两行"）⇒ 本条必须报红。
  gate.Row(L"\n## D32 方形口径：长名称不越出格底（单行省略号）");
  {
    {
      std::vector<mf::FolderWindow::Item> longItems;
      for (const auto& s : srcs) {
        mf::FolderWindow::Item it;
        it.name = L"这是一个非常非常长的文件夹名字用于两行截断";
        it.entryPath = s.p;
        it.missing = (std::wstring(s.p).find(L"\\no\\such\\") != std::wstring::npos);
        longItems.push_back(it);
      }
      widget.SetItems(std::move(longItems));
    }
    widget.SetGrid(mf::GridSpec{3, 3});
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    RenderSurface surf;
    bool rendered = widget.RenderToSurface(1.0, &surf);
    gate.Check(L"长名称帧渲染成功（判据有效）", rendered, L"");
    if (rendered) {
      const auto& L = widget.layout();
      const int band = 10;   // 检查"格底以下 10px"这条带
      int bleed = 0;
      std::wstring per;
      for (int i = 0; i < L.cellCount && i < 9; ++i) {
        const RECT c = L.cells[i];
        const int x0 = c.left - L.widget.left, x1 = c.right - L.widget.left;
        const int y0 = c.bottom - L.widget.top, y1 = y0 + band;
        int n = 0;
        // ⚠ D56（KI-176）：循环变量原名 y/x，与外层同名（C4456 遮蔽）⇒ 改名 sy/sx。
        for (int sy = (y0 < 0 ? 0 : y0); sy < y1 && sy < surf.h; ++sy) {
          for (int sx = (x0 < 0 ? 0 : x0); sx < x1 && sx < surf.w; ++sx) {
            const uint8_t* pxl = surf.Px(sx, sy);
            // "文字像素"判据：不透明且**足够亮**（白字），避开玻璃底色与其渐变
            if (pxl[3] > 150 && pxl[0] > 200 && pxl[1] > 200 && pxl[2] > 200) ++n;
          }
        }
        bleed += n;
        per += L"#" + std::to_wstring(i) + L"=" + std::to_wstring(n) + L" ";
      }
      gate.Check(L"长名称不越出格底（格底以下 10px 无文字像素）", bleed == 0,
            L"合计=" + std::to_wstring(bleed) + L"（格高=" +
                std::to_wstring(L.cells[0].bottom - L.cells[0].top) + L"px 逐格: " + per + L"）");
    }
    // 复位：换回探针原本的条目（否则后续段落的前置条件被本段污染）
    {
      std::vector<mf::FolderWindow::Item> back;
      for (const auto& s : srcs) {
        mf::FolderWindow::Item it;
        it.name = s.n;
        it.entryPath = s.p;
        it.missing = (std::wstring(s.p).find(L"\\no\\such\\") != std::wstring::npos);
        back.push_back(it);
      }
      widget.SetItems(std::move(back));
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }
  }

  // ================= ⑦e 形变期：**外框缩放**与**内部内容缩放**是否同步 =================
  //  用户上报（2026-10-15）：「发现一个内部缩放和外框缩放不同步的问题」。
  //  判据（都在同一帧的画面上量，不读布局数值）：
  //    · 外框 = alpha>20 像素的包围盒（边长比 → P_frame）
  //    · 内部 = 相邻两个图标中心的**间距**比（等比缩放的纯几何量 → P_icon；
  //      不用"图标宽度"是因为半透明边缘会让阈值化尺寸系统性偏小）
  //  同步的定义：逐帧 P_frame ≈ P_icon（容差 0.06）。若某一段 P_frame 一路领先，
  //    观感就是"外框先涨开、里面的图标慢半拍"——正是用户看到的现象。
  //  ⚠ 采样到 p=0.60（不是 0.30）：块趟权重为 0 之后"容器怎么画"没区别，但**缩放同步**在
  //    整段形变期都可见，采样范围必须覆盖到终态附近才能定位"不同步发生在哪一段"。
  gate.Row(L"\n## ⑦e 形变期内外缩放同步（外框 vs 内容）");
  {
    widget.SetGrid(mf::GridSpec{3, 3});
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.SetGrowAnimForTest(true);

    auto frameBB = [](const RenderSurface& s, int* w, int* h) {
      int l = s.w, t = s.h, r = -1, b = -1;
      for (int y = 0; y < s.h; ++y) {
        for (int x = 0; x < s.w; ++x) {
          if (s.bgra[(size_t)((size_t)y * (size_t)s.w + (size_t)x) * 4 + 3] > 20) {
            if (x < l) l = x; if (x > r) r = x;
            if (y < t) t = y; if (y > b) b = y;
          }
        }
      }
      *w = (r >= l) ? (r - l + 1) : 0;
      *h = (b >= t) ? (b - t + 1) : 0;
    };
    // 图标横向中心（用**饱和像素**列投影取带；取前两带中心距 = 图标间距）
    auto iconPitch = [](const RenderSurface& s) -> double {
      std::vector<int> col((size_t)s.w, 0);
      for (int y = 0; y < s.h; ++y) {
        for (int x = 0; x < s.w; ++x) {
          const uint8_t* p = s.Px(x, y);
          const int mx = std::max({(int)p[0], (int)p[1], (int)p[2]});
          const int mn = std::min({(int)p[0], (int)p[1], (int)p[2]});
          if (p[3] > 40 && mx - mn > 40) col[(size_t)x]++;
        }
      }
      std::vector<double> centers;
      int st = -1;
      for (int x = 0; x <= s.w; ++x) {
        const bool on = (x < s.w) && col[(size_t)x] >= 3;
        if (on && st < 0) st = x;
        if (!on && st >= 0) { centers.push_back((st + x - 1) / 2.0); st = -1; }
      }
      if (centers.size() < 2) return -1.0;
      return centers[1] - centers[0];
    };

    // 先量终态（p=1.0）做基准
    double pitchEnd = -1.0;
    int fwEnd = 0, fhEnd = 0;
    {
      RenderSurface f;
      if (widget.RenderToSurface(1.0, &f)) {
        frameBB(f, &fwEnd, &fhEnd);
        pitchEnd = iconPitch(f);
      }
    }
    gate.Row(L"     终态基准：外框 " + std::to_wstring(fwEnd) + L"x" + std::to_wstring(fhEnd) +
        L"px，图标间距 " + std::to_wstring((int)(pitchEnd + 0.5)) + L"px");

    // ---- 归因用：把**渲染器那一侧**的尺度算式重算一遍（与 Renderer.cpp 的 contentXf 同式）----
    //   为什么要这一段：上面的 P_icon/P_frame 只能说明"不同步"，不能说明"哪一侧不对"。
    //   ⚠⚠ 首版这里踩了**夹具失真**（当场自纠）：P_frame 取的是"实测外框 / 终态外框"，而
    //      外框来自**动画器实时驱动**的窗口尺寸，内容却由 `RenderToSurface(p)` 的**覆盖进度**驱动
    //      —— 两者是**不同来源的进度**（各差几帧），于是"不同步"里混进了夹具的分叉。
    //   ⇒ 现在改成**同一来源**：内容用覆盖进度 p，外框也用 p 按 `GrowRect` 的**等比口径**
    //      推算（`s = s0 + (1−s0)·p`，s0 = min(w0/w1,h0/h1)），再与真渲染画面量到的外框对照。
    //      这样"实测外框 ≈ 推算外框"本身就是一条**接线断言**（证明画面确实按 p 驱动）。
    gate.Row(L"     归因：外框按 GrowRect 等比口径由同一 p 推算（w1·s，s = s0+(1−s0)p）；"
        L"理论间距 = 95×min(w/fw,h/fh) 与量到的间距对照");

    int desync = 0, sampled = 0, skipped = 0;
    double worst = 0.0;
    double worstP = -1.0;
    std::wstring trace;
    // ⚠⚠ 夹具失真自纠（本轮实测抓出）：`Animator::progress()` 返回的是**已经过缓动**的进度
    //   （Animator.cpp: `const double p = Ease(t); progress_ = p;`），而 `RenderToSurface(p)` 把
    //   p **原样**交给内容缩放。首版直接传 0.05/0.10/… ⇒ 内容拿到**原始**进度、外框拿到的是
    //   **实时缓动**进度，两者差着半条曲线 —— 于是量出来的 17% 里混进了夹具自己的分叉。
    //   ⇒ 这里把采样值先过一遍**同一条展开曲线**，再同时用于"渲染内容"与"推算外框"。
    for (int pc = 5; pc <= 60; pc += 5) {
      const double raw = pc / 100.0;
      const double p = mf::Animator::EaseWith(raw, 0.4, 0.0, 0.2, 1.0);   // = Expand 曲线
      RenderSurface f;
      if (!widget.RenderToSurface(p, &f)) continue;
      int fw = 0, fh = 0;
      frameBB(f, &fw, &fh);
      const double pitch = iconPitch(f);
      // ---- D34：改用渲染器**内部审计的**两个尺度（不用像素反推）----
      //   为什么换掉（三版像素夹具都误报过，教训全部留档，别再走回去）：
      //     · 版一：把 `RenderToSurface(0.05)` 的**原始**进度当外框进度 —— 产品路径里
      //       `Animator::progress()` 给的是**已缓动**值（实测 raw 5% ⇒ eased 0.58%）⇒ 夹具自造分叉；
      //     · 版二：像素量的"图标间距"混着**块趟（微预览）内容** ⇒ 指标本身不代表内容尺度；
      //     · 版三：本段给的是**已缓动** p，但前 1~2 帧画面几乎为空（eased 0.58% ⇒ 窗口 ~40px），
      //       此时像素量到的"外框 44x68"是**抗锯齿边缘**、不是面板本体 ⇒ 读数无意义。
      //   ⇒ 判据只取渲染器审计值，且**跳过画面尚未成形的帧**（见下方按内容尺度设的下限）。
      const auto aud = widget.rendererForTest().morphScaleAuditForTest();
      if (!aud.valid || aud.contentScale <= 0.0f || aud.frameScale <= 0.0f) continue;
      // 画面成形门槛：内容尺度 < 8% 时窗口只有几十像素，任何像素读数都不可靠；
      //   同步性本身仍由审计值判定，这里只是把"无意义的采样点"排除，并**如实标出排除了几帧**。
      if (p <= 0.02) { ++skipped; continue; }   // 端点保真区不参与本判据
      ++sampled;
      // ---- D38 修正判据的**比较基准**（实测，非推理）----
      //   渲染器的内容尺度 = `min(w/fw, h/fh)`（**contain 取小**，见 Renderer 的 contentXf）。
      //   D34 建立本断言时外框是**纯等比**（fx == fy），所以"内容 vs 宽度轴 fx"与
      //   "内容 vs min(fx,fy)"**恰好等价**，两种写法都对。
      //   D38 给末端加了"补形变"之后 fx != fy ⇒ 两者不再等价：
      //     `frameAspect`=138% 时 fx=45%、fy=45/1.38=**32.6%**，而实测内容尺度=33% ——
      //     即内容**精确跟随 min(fx,fy)**、并没有落后；旧写法拿宽度轴当基准，
      //     于是把"宽度轴领先"误报成"内容落后 12%"（5/11 帧假告警）。
      //   ⇒ 基准改为 `min(fx, fy)` —— 这才是 D34 原意"内容不落后于外框"的正确形式。
      const double pfX = (double)aud.frameScale;
      const double pfY = (aud.frameAspect > 0.0f) ? (pfX / (double)aud.frameAspect) : pfX;
      const double pf = std::min(pfX, pfY);
      const double pi = (double)aud.contentScale;
      const double d = pi - pf;
      if (std::abs(d) > worst) { worst = std::abs(d); worstP = p; }
      if (std::abs(d) > 0.06) ++desync;
      trace += L"p" + std::to_wstring(pc) + L"%[框尺度=" + std::to_wstring((int)(pf * 100 + 0.5)) +
               L"% 内容尺度=" + std::to_wstring((int)(pi * 100 + 0.5)) + L"% Δ=" +
               std::to_wstring((int)(d * 100 + (d < 0 ? -0.5 : 0.5))) + L"% 宽高比=" +
               std::to_wstring((int)(aud.frameAspect * 100 + 0.5)) + L"%|像素:框" +
               std::to_wstring(fw) + L"x" + std::to_wstring(fh) + L" 间距=" +
               std::to_wstring((int)(pitch + 0.5)) + L"] ";
    }
    widget.SetGrowAnimForTest(false);
    gate.Row(L"     " + trace);
    gate.Row(L"     说明：p ≤ 0.02 为端点保真区（渲染器刻意走两趟、画面即收起态本身），不参与本判据；共排除 " +
        std::to_wstring(skipped) + L" 帧 —— 排除数如实报出，避免看起来全绿");
    if (sampled < 4) {
      gate.Row(L"     [SKIP] 有效采样不足（" + std::to_wstring(sampled) + L" 帧），本条不构成结论");
    } else {
      gate.Check(L"形变期内外缩放同步（**外框尺度 == 内容尺度**，容差 ±0.06）", desync == 0,
            L"不同步帧数=" + std::to_wstring(desync) + L"/" + std::to_wstring(sampled) +
                L"（另排除未成形帧 " + std::to_wstring(skipped) + L"）最大偏差=" +
                std::to_wstring((int)(worst * 100 + 0.5)) + L"% @p=" +
                std::to_wstring((int)(worstP * 100 + 0.5)) + L"%");
    }
  }

  // ================= ⑦c 收起动画：窗口必须**逐帧缩回**（回归守卫） =================
  // 为什么单开一节（2026-10-15 用户上报「收回还有一个 bug」）：
  //   收起时 `expanded_` 已为 false ⇒ `RelayoutAndRedraw()` 按收起态算布局，
  //   `layout_.widget` **已被覆写成收起包围盒** ⇒ 若拿它当插值终点则 from == to，
  //   窗口**第一帧就缩到最小**、只有内容在淡变（实测观感很跳）。
  //   修复靠"缓存展开态包围盒 + 收起时反向插值"；本断言把该修复钉死。
  //   破坏方式（门禁 0）：把 AnimatedWidgetRect 的 `collapsing ? 1-progress : progress`
  //     改回 `progress` ⇒ 本条必须报红。
  gate.Row(L"\n## 收起动画（内容逐帧缩回，非一帧跳完）");
  {
    widget.SetGrowAnimForTest(false);
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    const RECT we = widget.expandedWidgetRectForTest();
    const RECT wc = widget.layout().collapsedWidgetRect;
    const int ew = we.right - we.left, eh = we.bottom - we.top;
    const int cw = wc.right - wc.left, ch = wc.bottom - wc.top;
    widget.SetExpanded(false);                 // 开始收起（360ms，D30 后）
    // ---- 判别性断言（弱断言教训）：只断言"中途尺寸介于两端"**无法**区分方向错误 ----
    //   实测：把反向插值去掉（t=progress）后，"介于两端"依然成立 ⇒ 那条断言是弱的。
    //   真正的判别点在**动画开头**：收起刚启动时窗口必须**仍在展开态附近**
    //   （反向插值 ⇒ 起点=展开）；若起点是收起态，就是"第一帧直接缩到最小"这个 bug。
    int earlyW = -1, earlyH = -1;
    if (widget.animating()) {
      widget.TickAnimation();
      // ---- 2026-11-03（KI-290）：量**内容矩形**，不再量窗口 ----
      //   动画期窗口已改为"固定画布（两端并集）"，整段不变 ⇒ 量窗口会得到"恒等于并集"，
      //   这条断言就变成**恒真**（假绿）。用户看到的尺寸是内容矩形，量它才对。
      const RECT m = widget.AnimatedRectForTest(widget.animatorForTest().progress());
      earlyW = m.right - m.left; earlyH = m.bottom - m.top;
    }
    gate.Check(L"收起动画：**开头**内容仍在展开态附近（不是第一帧缩到最小）",
          earlyW * 10 >= ew * 7 && earlyH * 10 >= eh * 7,
          L"开头=" + std::to_wstring(earlyW) + L"x" + std::to_wstring(earlyH) + L" 展开=" +
              std::to_wstring(ew) + L"x" + std::to_wstring(eh) + L"（要求 ≥70%）");
    // 中段采样：推进到 progress ≥ 0.4 再取（尺寸应严格介于两端）
    int midW = -1, midH = -1;
    for (int i = 0; i < 400 && widget.animating(); ++i) {
      widget.TickAnimation();
      if (widget.animatorForTest().progress() >= 0.4) break;
      Sleep(1);
    }
    if (widget.animating()) {
      const RECT m = widget.AnimatedRectForTest(widget.animatorForTest().progress());
      midW = m.right - m.left; midH = m.bottom - m.top;
    }
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    gate.Check(L"收起动画：中途内容尺寸**严格介于**展开与收起之间（不是一帧跳完）",
          midW > cw && midW < ew && midH > ch && midH < eh,
          L"收起=" + std::to_wstring(cw) + L"x" + std::to_wstring(ch) + L" 中途=" +
              std::to_wstring(midW) + L"x" + std::to_wstring(midH) + L" 展开=" +
              std::to_wstring(ew) + L"x" + std::to_wstring(eh));
    gate.Check(L"收起动画：结束后窗口 == 收起态包围盒",
          (widget.rect().right - widget.rect().left) == cw &&
              (widget.rect().bottom - widget.rect().top) == ch,
          L"win=" + RectStr(widget.rect()) + L" 收起=" + RectStr(wc));
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    // ---- KI-129 诊断：收起全程的**窗口轨迹**（判"是窗口在跳，还是内容在跳"）----
    // 用户实测上报：「在角落收起时，首先会以中心收缩，然后再向角落方向**一瞬间移动**（抽动）」。
    // 把窗口矩形（尺寸@中心）逐帧记下来：展开态在角落会被工作区 clamp 推开 ⇒ 两端中心相距很远；
    //   线性插值不该出现"停住再跳"，有跳就在这里看得见。
    {
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const RECT weTr = widget.rect();
      widget.SetExpanded(false);
      std::wstring tr;
      int fr = 0;
      RECT prev{};
      long long jump = 0;
      const RECT start = widget.AnimatedRectForTest(0), finish = widget.AnimatedRectForTest(1);
      const double distance = (std::abs(start.left + start.right - finish.left - finish.right) +
                               std::abs(start.top + start.bottom - finish.top - finish.bottom)) / 2.0;
      double lastProgress = 0, excess = 0;
      while (widget.animating() && fr < 300) {
        if (widget.TickAnimation()) {
          // KI-290：轨迹要画**内容**（窗口已恒定），否则整段轨迹是一串相同值、诊断失效
          const double progress = widget.animatorForTest().progress();
          const RECT r = widget.AnimatedRectForTest(progress);
          const int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
          if (fr > 0) {
            const long long d = llabs((long long)cx - ((long long)prev.left + prev.right) / 2) +
                                llabs((long long)cy - ((long long)prev.top + prev.bottom) / 2);
            if (d > jump) jump = d;
            excess = std::max(excess, d - distance * std::abs(progress - lastProgress));
          }
          lastProgress = progress;
          if (fr < 10 || fr % 4 == 0) {
            tr += L"#" + std::to_wstring(fr) + L"(" + std::to_wstring(r.right - r.left) + L"x" +
                  std::to_wstring(r.bottom - r.top) + L"@" + std::to_wstring(cx) + L"," +
                  std::to_wstring(cy) + L") ";
          }
          prev = r;
          ++fr;
        }
        Sleep(2);
      }
      gate.Row(L"     收起轨迹：展开=" + RectStr(weTr) + L" → 末帧=" + RectStr(prev));
      gate.Row(L"     " + tr);
      // 两轴两帧分别向外取整与中心取整，每个中心误差至多 1px。
      gate.Check(L"收起：相邻帧内容中心位移不超过进度对应行程 + 4px", excess <= 4.0,
                 L"最大位移=" + std::to_wstring(jump) + L" 超额=" + std::to_wstring(excess));
      gate.Check(L"收起：轨迹帧数 ≥3（诊断有效）", fr >= 3, L"frames=" + std::to_wstring(fr));

      // ---- D38（2026-10-16 用户：「过渡动画不完整，收缩时会到一个大小后立刻变成一格大小，
      //      中间无过程」）----
      //   ⚠⚠ 上面那条"轨迹"只证明了"有帧、有位移"，**证明不了"最后一段是连续的"** ——
      //      D34 落地后这里一直绿，而末帧停在 86x86、随后硬跳到 120x85（实测）。
      //      根因是等比插值到不了非正方形端点（见 GrowRect 的 D38 注释）。
      //   ⇒ 本节补三类**判别性**断言（缺了它们同类问题会再次溜过）：
      //     ① **端点可达**：GrowRect(ε) 必须**逼近** from、GrowRect(1−ε) 逼近 to
      //     ② **末段连续**：末帧尺寸必须已经**接近**收起态（不再"停住"）
      //     ③ **过冲外推**：p>1 时窗口必须**真的比终态大**（D53 新增；旧代码在此恒等）
      //
      //   ⚠⚠ 2026-10-16（D53）**更正本节 ① 的写法** —— 这原先是两条**恒真**断言（永绿门禁）：
      //     旧写法 `GrowRect(0) == from` / `GrowRect(1) == to` 是**函数前两行直接 return** 的
      //     结果（`if (p == 0) return from; if (p == 1) return to;`）⇒ 无论等比式写成什么、
      //     无论两端宽高比差多少，都**永远为真**。它守不住 D38 想守的东西：
      //     真正会红的形式是"**ε 处**是否已经贴近端点"（= 等比式能否达到端点）。
      //     实测：3×3 方形面板下 ε=0.001 的差 ≤1px ✓ 绿；而**空态**（收起 95×95 ↔ 展开
      //     190×109，两端宽高比不同）差 40px ⇒ 本节会**正确报红** ——
      //     这正是 D39 只修了"收起端是正方形"、没保证"展开端也是正方形"的残留缺陷
      //     （登记为 KI-169，本轮不动几何，留给下一批）。本条现在**有判别力**了。
      {
        const RECT g0 = mf::FolderWindow::GrowRect(0.0, wc, we);
        const RECT g1 = mf::FolderWindow::GrowRect(1.0, wc, we);
        gate.Check(L"D38 端点保真：GrowRect(0) == 收起态（逐值）",
              g0.left == wc.left && g0.top == wc.top && g0.right == wc.right &&
                  g0.bottom == wc.bottom,
              L"GrowRect(0)=" + RectStr(g0) + L" 收起=" + RectStr(wc));
        gate.Check(L"D38 端点保真：GrowRect(1) == 展开态（逐值）",
              g1.left == we.left && g1.top == we.top && g1.right == we.right &&
                  g1.bottom == we.bottom,
              L"GrowRect(1)=" + RectStr(g1) + L" 展开=" + RectStr(we));
        // ---- ①（判别性）端点**可达**：ε 处必须已经贴近端点 ----
        //   阈值 2px：正常（两端宽高比相同）实测 ≤1px（lround 残差）；若等比式达不到端点
        //   （例如空态那种两端不同比），差会到几十像素 ⇒ 报红。
        const RECT e0 = mf::FolderWindow::GrowRect(0.001, wc, we);
        const RECT e1 = mf::FolderWindow::GrowRect(0.999, wc, we);
        const int d0w = std::abs((int)(e0.right - e0.left) - cw);
        const int d0h = std::abs((int)(e0.bottom - e0.top) - ch);
        const int d1w = std::abs((int)(e1.right - e1.left) - (int)(we.right - we.left));
        const int d1h = std::abs((int)(e1.bottom - e1.top) - (int)(we.bottom - we.top));
        gate.Check(L"D53 端点**可达**：GrowRect(0.001) 已贴近收起端（等比式能达到端点）",
              d0w <= 2 && d0h <= 2,
              L"ε处=" + RectStr(e0) + L" 收起=" + RectStr(wc) + L" 差=" +
                  std::to_wstring(d0w) + L"," + std::to_wstring(d0h) +
                  L"（要求 ≤2px；非正方形展开端会在这里报红 —— 见 KI-169）");
        gate.Check(L"D53 端点**可达**：GrowRect(0.999) 已贴近展开端",
              d1w <= 2 && d1h <= 2,
              L"1−ε处=" + RectStr(e1) + L" 展开=" + RectStr(we) + L" 差=" +
                  std::to_wstring(d1w) + L"," + std::to_wstring(d1h) + L"（要求 ≤2px）");
        // ② 末段连续：末帧尺寸与收起态的差必须很小（原 bug 是差 34px 宽）
        const int prevW = prev.right - prev.left, prevH = prev.bottom - prev.top;
        const int dw = (prevW > cw) ? (prevW - cw) : (cw - prevW);
        const int dh = (prevH > ch) ? (prevH - ch) : (ch - prevH);
        gate.Check(L"D38 收起末帧已接近收起态（末段连续，不是'停住后硬跳'）",
              dw <= 8 && dh <= 8,
              L"末帧=" + std::to_wstring(prevW) + L"x" + std::to_wstring(prevH) + L" 收起=" +
                  std::to_wstring(cw) + L"x" + std::to_wstring(ch) + L" 宽差=" +
                  std::to_wstring(dw) + L" 高差=" + std::to_wstring(dh) + L"（要求 ≤8）");
        // ---- ③ 过冲**外推**（D53 新增，取代原"kTailP 交接连续"那条）----
        //   ⚠ 原 ③ 测的是"补形变段与等比段在 kTailP=0.85 处接得上" —— 但**那个机制在 D39
        //     就被撤掉了**（FolderWindow 的 GrowRect 注释里只剩历史留痕），
        //     `GrowRect` 现在是 p 的单一连续函数 ⇒ 该断言**永远不会失败**（±0.001 的步长
        //     不可能跳 2px）。属"永久无效断言"，本轮换成 D53 真正需要守的东西：
        //     **p>1（弹簧过冲）必须让窗口真的变大** —— 旧代码 `p >= 1 → return to` 在这里恒等。
        //   实测：275px 面板、ζ=0.8 的峰值 1.0152 ⇒ 窗口 +3px（275→278）。
        const double overP = 1.0152;
        const RECT ov = mf::FolderWindow::GrowRect(overP, wc, we);
        const int ovW = ov.right - ov.left, ovH = ov.bottom - ov.top;
        const int weW = we.right - we.left, weH = we.bottom - we.top;
        gate.Check(L"D53 过冲**外推**：p=1.0152 的窗口必须大于终态（过冲真的上屏）",
              ovW > weW && ovH > weH,
              L"p=1.0152=" + std::to_wstring(ovW) + L"x" + std::to_wstring(ovH) + L" 终态=" +
                  std::to_wstring(weW) + L"x" + std::to_wstring(weH) +
                  L"（旧实现在这里恒等 —— 过冲被 `p>=1 return to` 吃掉）");
      }
    }
  }
}
}  // namespace mf::probe
