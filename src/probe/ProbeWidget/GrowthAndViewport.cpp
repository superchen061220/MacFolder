#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include <cmath>
#include <algorithm>
#include <cstdio>

namespace mf::probe {
void WidgetCases::Snapshots() {
  // ================= ⑦ 定序截图（B4 切片 4：收起 / 动画中 / 展开完成） =================
  gate.Row(L"\n## 定序截图");
  {
    // ⚠ 先把状态复位到"3×3 + 9 项"：上面的翻页测试把网格改成了 5×4/21 项，
    //   不恢复的话三张截图尺寸就不一致，"体积递增"这个判据会被污染。
    widget.SetGrid(mf::GridSpec{3, 3});
    {
      std::vector<mf::FolderWindow::Item> nine;
      for (int i = 0; i < 9; ++i) {
        mf::FolderWindow::Item it;
        it.name = L"条目 " + std::to_wstring(i);
        it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
        nine.push_back(it);
      }
      widget.SetItems(std::move(nine));
    }
    widget.RelayoutAndRedraw();
    // 走**产品自己的渲染路径**（FolderWindow::RenderToSurface），不是另画一份 ——
    //   这样截图与用户看到的是同一条代码路径；且**不抓屏**（红线①无冲突）。
    // "动画中"那一帧用 progress=0.5 渲染，**与真实时序无关**，每次跑逐字节可复现。
    struct Shot { const wchar_t* name; double progress; bool expand; };
    const Shot shots[] = {
        {L"01-收起态", 1.0, false},
        {L"02-动画中(progress=0.5)", 0.5, true},
        {L"03-展开完成", 1.0, true},
    };
    int written = 0;
    for (const auto& s : shots) {
      if (s.expand) {
        widget.SetExpanded(true);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      } else {
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      }
      RenderSurface surf;
      if (!widget.RenderToSurface(s.progress, &surf)) {
        gate.Check(L"渲染到缓冲（定序截图）", false, std::wstring(L"失败: ") + s.name);
        continue;
      }
      const std::wstring png = dir + L"\\expand-" + s.name + L".png";
      if (Renderer::SavePng(png, surf)) {
        ++written;
        gate.Row(L"     已写 " + png + L" (" + std::to_wstring(surf.w) + L"x" +
            std::to_wstring(surf.h) + L")");
      } else {
        gate.Check(L"写 PNG（定序截图）", false, png);
      }
    }
    gate.Check(L"定序截图 3 张全部落盘", written == 3, L"written=" + std::to_wstring(written));

    // 三张图的"内容量"必须递增（动画中应介于收起与展开之间）——
    //   这正是"动画真的在动"的可判定证据，而不是三张一样的图。
    auto opaqueOf = [this](const std::wstring& path) -> long long {
      const std::wstring full = dir + L"\\expand-" + path;
      HANDLE h = CreateFileW(full.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h == INVALID_HANDLE_VALUE) return -1;
      DWORD sz = GetFileSize(h, nullptr);
      CloseHandle(h);
      return (long long)sz;
    };
    const long long a = opaqueOf(L"01-收起态.png");
    const long long b = opaqueOf(L"02-动画中(progress=0.5).png");
    const long long c = opaqueOf(L"03-展开完成.png");
    gate.Row(L"     PNG 体积：收起=" + std::to_wstring(a) + L" 动画中=" + std::to_wstring(b) +
        L" 展开=" + std::to_wstring(c));
    gate.Check(L"展开完成 PNG 明显大于收起态（内容真的变多）", a > 0 && c > a * 2,
          L"收起=" + std::to_wstring(a) + L" 展开=" + std::to_wstring(c));
    gate.Check(L"动画中 PNG 介于收起与展开之间", a > 0 && b > a && b < c,
          L"收起=" + std::to_wstring(a) + L" 动画中=" + std::to_wstring(b) + L" 展开=" +
              std::to_wstring(c));
  }
}

std::vector<long long> WidgetCases::GrowthAndViewport() {
  // ---- (c2) D65：**逐轴插值**（"一个窗口"口径）----
  //   为什么必须单列（本轮最重要的门禁教训）：上面 (a)~(c) 那几条 —— 端点逐值、尺寸单调、
  //   中心落在中点、亚像素非整数、内容被整数窗口包含 —— 在**等比**和**逐轴**两种实现下
  //   **全部为真**。也就是说把 `GrowRectF` 改回 `w1 * s`（s = s0+(1−s0)p），既有的 260 条
  //   断言一条都不会红；审计 P1-1 的 40px 首帧跳变正是这样活了一整个批次的（KI-169 同族）。
  //   ⇒ 本组三条专钉"两种口径的差异本身"，任何一边退化都会当场报红：
  //     ① 首帧连续性：p→0⁺ 必须贴着收起端（等比口径在空态差 40.5px）；
  //     ② 逐轴线性：p=0.5 时宽、高**各自**恰为两端中点（等比口径高度差 20.3px）；
  //     ③ 判停行程与几何同源：TravelPx == max(|Δw|,|Δh|)（分叉了就是"判停以为还剩 1px、
  //        实际跳了 3px"，KI-102 同族）。
  {
    struct AxisCase {
      std::wstring name;
      RECT from;
      RECT to;
    };
    const AxisCase cases[] = {
        {L"空态 95×95→190×109", RECT{0, 0, 95, 95}, RECT{0, 0, 190, 109}},
        {L"非方形 95×95→445×360", RECT{0, 0, 95, 95}, RECT{0, 0, 445, 360}},
        {L"方形 95×95→275×275", RECT{0, 0, 95, 95}, RECT{0, 0, 275, 275}},
    };
    for (const auto& c : cases) {
      const double w0 = (double)(c.from.right - c.from.left);
      const double h0 = (double)(c.from.bottom - c.from.top);
      const double w1 = (double)(c.to.right - c.to.left);
      const double h1 = (double)(c.to.bottom - c.to.top);

      // ① 首帧连续性（这条就是审计 P1-1 的可判定形式）
      //   p 取 1e-6 而不是 0：p=0 有"端点逐值"短路，会掩盖不连续 —— 必须看 0⁺ 的极限。
      const mf::FloatRect e = mf::FolderWindow::GrowRectFForTest(1.0e-6, c.from, c.to);
      const double dwE = std::fabs(((double)e.right - (double)e.left) - w0);
      const double dhE = std::fabs(((double)e.bottom - (double)e.top) - h0);
      gate.Check(L"D65 首帧无跳变：" + c.name + L"（p→0⁺ 与收起端差 ≤0.01px）",
            dwE <= 0.01 && dhE <= 0.01,
            L"Δw=" + std::to_wstring(dwE) + L"px Δh=" + std::to_wstring(dhE) +
                L"px（等比口径在空态此处 Δh≈40.5px）");

      // ② 逐轴线性：宽、高各自走各自的中点（等比口径只有"短边"那一轴对，另一轴会偏）
      const mf::FloatRect m = mf::FolderWindow::GrowRectFForTest(0.5, c.from, c.to);
      const double mw = (double)m.right - (double)m.left;
      const double mh = (double)m.bottom - (double)m.top;
      const double expW = (w0 + w1) / 2.0;
      const double expH = (h0 + h1) / 2.0;
      gate.Check(L"D65 逐轴线性：p=0.5 时宽高**各自**为两端中点（非等比）",
            std::fabs(mw - expW) <= 0.01 && std::fabs(mh - expH) <= 0.01,
            L"实测 " + std::to_wstring(mw) + L"×" + std::to_wstring(mh) + L"，期望 " +
                std::to_wstring(expW) + L"×" + std::to_wstring(expH) + L"（等比会给 " +
                std::to_wstring(w1 * (std::min(w0 / w1, h0 / h1) + 1.0) / 2.0) + L"×" +
                std::to_wstring(h1 * (std::min(w0 / w1, h0 / h1) + 1.0) / 2.0) + L"）");

      // ③ 全段端点闭合：p=1 必须逐值等于 to（浮点 epsilon 级）
      const mf::FloatRect f1 = mf::FolderWindow::GrowRectFForTest(1.0, c.from, c.to);
      gate.Check(L"D65 终点闭合：" + c.name + L"（p=1 逐值等于展开端）",
            f1.left == (float)c.to.left && f1.top == (float)c.to.top &&
                f1.right == (float)c.to.right && f1.bottom == (float)c.to.bottom,
            L"浮点=(" + std::to_wstring(f1.left) + L"," + std::to_wstring(f1.top) + L"," +
                std::to_wstring(f1.right) + L"," + std::to_wstring(f1.bottom) + L")");
    }

    // ③ TravelPx 必须与几何**同源**：判停用的是"看得见的位移"，逐轴下就是两边变化量的较大者。
    //   若 TravelPx 仍按"等比因子 × 最大边"算，判停点会与实际运动错开（KI-102 同族）。
    {
      RECT cf{};
      RECT ef{};
      widget.WidgetEndpoints(&cf, &ef);
      const double cw = (double)(cf.right - cf.left);
      const double ch = (double)(cf.bottom - cf.top);
      const double ew = (double)(ef.right - ef.left);
      const double eh = (double)(ef.bottom - ef.top);
      const double want = (std::max)(std::fabs(ew - cw), std::fabs(eh - ch));
      gate.Check(L"D65 判停行程与几何同源（TravelPx == max(|Δw|,|Δh|)）",
            std::fabs(widget.TravelPx() - want) < 0.5,
            L"TravelPx=" + std::to_wstring(widget.TravelPx()) + L"px，几何给 " +
                std::to_wstring(want) + L"px");
    }
  }

  // ---- (d) D59 **接线层**：产品路径真的把浮点视口交给了渲染器吗？----
  //   为什么必须单列（KI-092 家族："接线层门禁盲区"）：上一组只证明 `GrowRectF` 算得对；
  //   若 `UpdateLayeredContent` 里那行 `in.viewportF = ...` 被漏掉/删掉，几何断言**依旧全绿**，
  //   而屏幕上的台阶一点没少。⇒ 本组读**渲染器侧**的落点（`Renderer::viewportFForTest`），
  //   记录点在真正使用它的 `RenderPass` 里，不是探针另算一份。
  {
    widget.SetGrowAnimForTest(false);
    const int early = widget.earlyResizeCountForTest();
    const int resized = widget.surfaceResizeCountForTest();
    widget.SetExpanded(false);   // 先复位到收起态并跑完（清掉上一段遗留的动画状态）
    // G3：同 ProbeSettings——固定次数在 DComp（无 flush）下覆盖不到动画时长
    for (int guard = 0; guard < 20000 && widget.animating(); ++guard) {
      widget.TickAnimation();
      if (guard % 256 == 255) Sleep(1);
    }
    widget.SetExpanded(true);
    int validFrames = 0, fracFrames = 0;
    for (int guard = 0; guard < 300 && widget.animating(); ++guard) {
      // ⚠ 2026-10-21（B6 回归实测）：**必须给一个最小节拍**。
      //   本段验的是"渲染器收到的视口是小数"，而动画进度由**真实时钟**推进；
      //   探针窗口不显示（没有 vsync 等待，见 TickAnimation 尾部的 DwmFlush）时，
      //   紧循环一帧只要几十微秒 ⇒ 300 帧只推进个位数毫秒 ⇒ 视口几乎恒为整数，
      //   断言会**间歇性**红（实测 10 次里 2 次：46/295 与 0/300，后者连动画都没跑完）。
      //   加 1ms 节拍后与"真实帧间隔"同量级，断言本身一字未改。
      ::Sleep(1);
      widget.TickAnimation();
      const mf::FloatRect vf = widget.rendererForTest().viewportFForTest();
      if (!vf.valid()) continue;
      ++validFrames;
      const float wv = vf.right - vf.left;
      const float hv = vf.bottom - vf.top;
      if (std::fabs(wv - std::round(wv)) > 0.05f || std::fabs(hv - std::round(hv)) > 0.05f) {
        ++fracFrames;
      }
    }
    // G3：同 ProbeSettings——固定次数在 DComp（无 flush）下覆盖不到动画时长
    for (int guard = 0; guard < 20000 && widget.animating(); ++guard) {
      widget.TickAnimation();
      if (guard % 256 == 255) Sleep(1);
    }
    RenderSurface tmp;
    widget.RenderToSurface(1.0, &tmp);   // 静止路径（产品同一处 `if (anim_.running() && …)` 守卫）
    const mf::FloatRect after = widget.rendererForTest().viewportFForTest();
    if (!widget.DCompPresentationEnabled()) {
      const int changes = widget.surfaceResizeCountForTest() - resized;
      const int premature = widget.earlyResizeCountForTest() - early;
      gate.Check(L"开合换画布：新帧提交前窗口仍保持上一帧尺寸",
                 changes >= 2 && premature == 0,
                 L"换画布=" + std::to_wstring(changes) + L" 提前改窗=" + std::to_wstring(premature));
    }
    gate.Check(L"D59 接线：生长期间渲染器**每帧**都收到浮点视口（漏接 viewportF ⇒ 0 帧 ⇒ 红）",
          validFrames >= 10,
          L"收到=" + std::to_wstring(validFrames) + L" 帧（展开段约 60 帧）");
    gate.Check(L"D59 接线：其中**多数帧**的视口宽/高是小数（亚像素真的进了渲染器，不是只传整数）",
          validFrames > 0 && fracFrames * 2 >= validFrames,
          L"小数帧=" + std::to_wstring(fracFrames) + L"/" + std::to_wstring(validFrames));
    gate.Check(L"D59 接线：静止帧**不带**浮点视口（静止/翻页仍走整数视口，行为不变）", !after.valid(),
          std::wstring(after.valid() ? L"静止帧仍带视口 ⇒ 分派条件写宽了" : L"静止帧视口=空"));
  }

  // ---- (c) 交叉淡变权重曲线：端点必须精确、重叠区不得为空 ----
  {
    gate.Check(L"交叉淡变：p=0 块权重=1.0（起点就是块本身）",
          mf::Renderer::BlockAlphaFor(0.0) == 1.0f,
          L"实测=" + std::to_wstring(mf::Renderer::BlockAlphaFor(0.0)));
    gate.Check(L"交叉淡变：p=0 面板权重=0.0（面板内容尚未出现）",
          mf::Renderer::PanelAlphaFor(0.0) == 0.0f,
          L"实测=" + std::to_wstring(mf::Renderer::PanelAlphaFor(0.0)));
    gate.Check(L"交叉淡变：p=1 块权重=0.0、面板权重=1.0（终点就是面板本身）",
          mf::Renderer::BlockAlphaFor(1.0) == 0.0f && mf::Renderer::PanelAlphaFor(1.0) == 1.0f,
          L"块=" + std::to_wstring(mf::Renderer::BlockAlphaFor(1.0)) +
              L" 面板=" + std::to_wstring(mf::Renderer::PanelAlphaFor(1.0)));
    // 全程必须有内容：块权重与面板权重之和在任意进度都 > 0（否则会出现"空帧"）
    double minSum = 2.0;
    for (int i = 0; i <= 100; ++i) {
      const double p = i / 100.0;
      const double s = mf::Renderer::BlockAlphaFor(p) + mf::Renderer::PanelAlphaFor(p);
      if (s < minSum) minSum = s;
    }
    gate.Check(L"交叉淡变：全程权重和 > 0（不存在空帧）", minSum > 0.0,
          L"最小权重和=" + std::to_wstring(minSum));
    // 单调性：块权重不增、面板权重不减（不会"回弹"造成闪动）
    bool mono = true;
    for (int i = 1; i <= 100; ++i) {
      const double p0 = (i - 1) / 100.0, p1 = i / 100.0;
      if (mf::Renderer::BlockAlphaFor(p1) > mf::Renderer::BlockAlphaFor(p0) + 1e-6) mono = false;
      if (mf::Renderer::PanelAlphaFor(p1) < mf::Renderer::PanelAlphaFor(p0) - 1e-6) mono = false;
    }
    gate.Check(L"交叉淡变：块权重单调不增、面板权重单调不减", mono, mono ? L"单调" : L"有回弹");
  }

  // ---- (c2) D41 时序一致性：名称 alpha 必须**与几何同一个进度 t** ----
  //   为什么要单列（**这条是本轮门禁 0 双向证明当场抓出的覆盖缺口**）：
  //     D41 第一步的核心是"消除名称的**另一条时间轴**"（原先对 t 再重映射一次 0.40→0.66）。
  //     但我最初**没有为它写任何断言** ⇒ 门禁 0 把窗口改回旧值后**全绿**
  //     （实测：破坏 P2 未被抓到）—— 即"改回去了也没人知道"。
  //   判据（与产品同源、不重写算式）：
  //     ① 窗口边界精确：alpha(0.55)=0、alpha(0.80)=1
  //     ② 单调不减（不许先亮后暗）
  //     ③ **同相性**：中点 alpha(0.675)=0.5 —— 一旦换回 0.40/0.66 窗口，这三个点立刻不成立
  {
    gate.Check(L"D41 名称 alpha：下界精确为 0（t=0.55 才开始出现）",
          mf::Renderer::NameAlphaFor(0.55) == 0.0f,
          L"实测=" + std::to_wstring(mf::Renderer::NameAlphaFor(0.55)));
    gate.Check(L"D41 名称 alpha：上界精确为 1（t=0.80 已完全可见）",
          mf::Renderer::NameAlphaFor(0.80) == 1.0f,
          L"实测=" + std::to_wstring(mf::Renderer::NameAlphaFor(0.80)));
    const float mid = mf::Renderer::NameAlphaFor(0.675);
    gate.Check(L"D41 名称 alpha 与几何**同相**（中点 t=0.675 ⇒ 0.5，换回旧窗口即红）",
          std::fabs(mid - 0.5f) < 1e-5f,
          L"实测=" + std::to_wstring(mid) + L" 期望=0.5");
    bool mono2 = true;
    for (int i = 1; i <= 200; ++i) {
      const double p0 = (i - 1) / 200.0, p1 = i / 200.0;
      if (mf::Renderer::NameAlphaFor(p1) < mf::Renderer::NameAlphaFor(p0) - 1e-6) mono2 = false;
    }
    gate.Check(L"D41 名称 alpha 单调不减（不会先亮后暗）", mono2, mono2 ? L"单调" : L"有回落");
  }

  // ---- (d) 定序帧：块矩形 → 展开包围盒，画布必须严格递增 ----
  // 复位到 3×3 + 9 项（与前序测试无关的固定前提）
  widget.SetGrid(mf::GridSpec{3, 3});
  {
    std::vector<mf::FolderWindow::Item> nine;
    for (int i = 0; i < 9; ++i) {
      mf::FolderWindow::Item it;
      it.name = L"条目 " + std::to_wstring(i);
      it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
      nine.push_back(it);
    }
    widget.SetItems(std::move(nine));
  }
  widget.SetExpanded(true);
  while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  // 动画器此刻已停，显式让 RenderToSurface 走"生长"路径（与产品同一条路径）
  widget.SetExpanded(true);
  while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  widget.SetGrowAnimForTest(true);
  // 定序帧尺寸必须与"产品默认方向"的包围盒一致（把上面那条分叉钉成断言）
  {
    const RECT wr = widget.rect();
    const RECT wg = widget.layout().widget;
    gate.Check(L"生长定序帧：窗口尺寸 == 展开包围盒尺寸",
          (wr.right - wr.left) == (wg.right - wg.left) &&
              (wr.bottom - wr.top) == (wg.bottom - wg.top),
          L"窗口=" + RectStr(wr) + L" widget=" + RectStr(wg));
  }
  const double progs[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  int grown = 0;
  std::vector<long long> areas;
  for (double p : progs) {
    RenderSurface surf;
    if (!widget.RenderToSurface(p, &surf)) {
      gate.Check(L"渲染生长帧", false, L"progress=" + std::to_wstring(p));
      continue;
    }
    wchar_t nm[64]{};
    swprintf_s(nm, L"anim-lp-%03d.png", (int)(p * 100 + 0.5));
    if (Renderer::SavePng(dir + L"\\" + nm, surf)) {
      ++grown;
      areas.push_back((long long)surf.w * surf.h);
    }
  }
  widget.SetGrowAnimForTest(false);
  gate.Check(L"生长定序帧 5 张全部落盘", grown == 5, L"written=" + std::to_wstring(grown));

  // ---- D37（2026-10-16 用户：「因为内部下方显示文字，让收缩时会产生下方间距大的问题」）----
  //   额外 dump 一段**细粒度**序列（每 5%），供"名称淡入区间"的改码前对照与量测使用。
  //   为什么要更密：原先只有 0/25/50/75/100 五个点，而名称淡入区间是 t 0.70→0.92 ——
  //   落在 75% 与 100% **之间**，5 个采样点根本看不清"哪一帧开始出现文字"
  //   （实测：p=75 时 nameAlpha 仅 0.23，肉眼几乎辨不出）。
  {
    widget.SetGrowAnimForTest(true);
    int fine = 0;
    for (int i = 0; i <= 20; ++i) {
      const double p = i / 20.0;
      RenderSurface surf;
      if (!widget.RenderToSurface(p, &surf)) continue;
      wchar_t nm[64]{};
      swprintf_s(nm, L"namefade-p%03d.png", (int)(p * 100 + 0.5));
      if (Renderer::SavePng(dir + L"\\" + nm, surf)) ++fine;
    }
    widget.SetGrowAnimForTest(false);
    gate.Check(L"D37 细粒度生长帧 21 张全部落盘", fine == 21, L"written=" + std::to_wstring(fine));
  }

  // ---- D40（2026-10-16 用户：「收缩时还会出现间距不等的问题」）----
  //   ⚠⚠ 上面那段 namefade 序列**没有覆盖用户的路径**（我自己的量测盲区，如实记录）：
  //     它是"动画器已停 + RenderToSurface(p) 直接传进度"，此时 `anim_.kind()` 不是 Collapse
  //     ⇒ `in.morphReversed == false`，内容插值走的是**展开方向**；
  //     而用户看到的是 `SetExpanded(false)` 启动的**真实收起**（`morphReversed == true`，
  //     内容插值方向相反）。两者不是同一条渲染路径。
  //   ⇒ 这里补一段**真实收起动画**的逐帧 dump：真的启动收起、每 tick 一帧、
  //     `UpdateLayeredContent` 走产品同一条路径，再把该帧**渲回离屏**落盘。
  {
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.SetGrowAnimForTest(true);
    const bool started = widget.SetExpanded(false);   // 启动真实收起
    int col = 0;
    // ---- D53b：逐帧记下"8×8 亮度指纹 + 进度"，用于**收起端内容身份**断言 ----
    //   ⚠⚠ 为什么要补这条（**我自己的断言集漏了这个缺陷，用户当场发现**，如实留痕）：
    //     D53 放开 `p>1` 后，收起方向出现 `morphT = 1−p < 0` 的帧；当时两处形变判据都写
    //     `morphT > 0` ⇒ 这些帧掉进"MA/MB = 恒等"的兜底分支 ⇒ **把面板内容按原始 layout
    //     坐标画进已收缩的窗口**（实测 collapse-p010：94×94 窗口里露出被裁的"条目 N"
    //     文字与半截图标）—— 用户看到的就是"收起时内部位置一瞬间偏移"。
    //   ⚠ 既有断言为什么全部漏过（三层叠加，缺一条都不会漏）：
    //     ① "画面冻结守卫"量的是**连续相同画面**，而错误画面**每帧都在变** ⇒ 它必然通过；
    //     ② 像素级断言（过冲上屏、位图尺寸）只覆盖了**展开**方向（收起方向的过冲没查过）；
    //     ③ D46/D51 的"内容 ⊆ 容器"在错误画面下也成立（面板内容被 fillXf 铺进窗口，确实在容器里）
    //        ⇒ 判据方向错了：缺陷不是"越界"，而是"**画错了东西**"。
    //     教训与 KI-166 同族：**一个方向的夹具** + **一个不敏感的量**，叠加起来刚好放过缺陷。
    //   ⇒ 本条判据盯"画面身份"：过冲帧与**静止收起态**的 8×8 亮度指纹之差（阈值由实测夹出）。
    auto fingerprint = [](const RenderSurface& s, double* out64) {
      for (int i = 0; i < 64; ++i) out64[i] = 0.0;
      if (s.w <= 0 || s.h <= 0) return;
      double sum[64] = {0.0};
      long long cnt[64] = {0};
      for (int y = 0; y < s.h; ++y) {
        const int gy = (y * 8) / s.h;
        for (int x = 0; x < s.w; ++x) {
          const size_t k = ((size_t)y * (size_t)s.w + (size_t)x) * 4;
          const int lum = (std::max)((int)s.bgra[k + 2],
                                     (std::max)((int)s.bgra[k + 1], (int)s.bgra[k]));
          const int g = gy * 8 + (x * 8) / s.w;
          sum[g] += lum;
          ++cnt[g];
        }
      }
      for (int i = 0; i < 64; ++i) out64[i] = cnt[i] ? (sum[i] / (double)cnt[i]) : 0.0;
    };
    std::vector<double> prints;      // 每帧 64 个格均值
    std::vector<double> progSeen;
    while (widget.animating() && col < 200) {
      if (widget.TickAnimation()) {
        RenderSurface surf;
        // 用当前进度把该帧渲回离屏（与窗口这一帧同源：同一个 progress）
        const double pg = widget.animatorForTest().progress();
        if (widget.RenderToSurface(pg, &surf)) {
          double f[64];
          fingerprint(surf, f);
          prints.insert(prints.end(), f, f + 64);
          progSeen.push_back(pg);
          wchar_t nm[64]{};
          swprintf_s(nm, L"collapse-p%03d.png", col);
          if (Renderer::SavePng(dir + L"\\" + nm, surf)) ++col;
        }
      }
      Sleep(2);
    }
    // 参考帧 = **静止收起态**（动画器已停 ⇒ 静态路径 + 收起包围盒窗口）
    double refPrint[64] = {0.0};
    RenderSurface endSurf;
    const bool okEnd = widget.RenderToSurface(1.0, &endSurf);
    if (okEnd) fingerprint(endSurf, refPrint);
    double maxDist = -1.0, maxDistAt = -1.0;
    int overFrames = 0;
    for (size_t i = 0; i < progSeen.size(); ++i) {
      if (!(progSeen[i] > 1.0)) continue;      // 只查**过冲区**（p > 1；展开方向不适用本条）
      ++overFrames;
      double d = 0.0;
      for (int k = 0; k < 64; ++k) d += std::fabs(prints[i * 64 + (size_t)k] - refPrint[k]);
      d /= 64.0;
      if (d > maxDist) { maxDist = d; maxDistAt = progSeen[i]; }
    }
    widget.SetGrowAnimForTest(false);
    gate.Check(L"D40 真实收起动画逐帧 dump（≥10 帧，供间距量测）", col >= 10,
          L"started=" + std::to_wstring(started ? 1 : 0) + L" frames=" + std::to_wstring(col));
    // ---- D53b：收起端「过冲帧」的画面身份 ----
    //   ⚠ 2026-10-20（ζ 改为 1.0 临界阻尼）：**过冲帧的存在性本身随 ζ 而变** ——
    //     临界支单调逼近、永不穿越 1 ⇒ 收起方向**不应该有** p>1 的帧。
    //     故本条按 ζ 分支（仍然双向，不是放宽）：
    //       · ζ ≥ 1：要求 overFrames == 0（若又冒出过冲帧 ⇒ 说明 ζ 被调回 <1 或曲线被改坏）；
    //       · ζ < 1：保持原契约（≥3 帧，且这些帧的画面必须仍是"收起态"）。
    {
      const mf::Animator::SpringConfig dscNow{};
      const double zNow = dscNow.damping / (2.0 * std::sqrt(dscNow.stiffness * dscNow.mass));
      const bool framesOk = (zNow >= 1.0) ? (overFrames == 0) : (overFrames >= 3);
      const bool pixelsOk = (overFrames == 0) || (maxDist >= 0.0 && maxDist <= 12.0);
      gate.Check(L"D53b 收起端过冲帧的画面必须仍是「收起态」（临界阻尼下应为 0 帧）",
            okEnd && framesOk && pixelsOk,
            L"过冲帧=" + std::to_wstring(overFrames) + L"（ζ=" + std::to_wstring(zNow) +
                L"：临界支期望 0 帧）与静止收起态的 8×8 亮度指纹最大差=" +
                std::to_wstring((int)(maxDist + 0.5)) + L"（阈值 ≤12）@progress=" +
                std::to_wstring(maxDistAt) +
                L"；撤掉 D53b 修复后实测差 = 35（同一夹具、11 个过冲帧全员劣化）");
    }
  }
  return areas;
}
}  // namespace mf::probe
