#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include "common/Dpi.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mf::probe {
void WidgetCases::MorphContinuity(const std::vector<long long>& areas) {
  // ---- D46（2026-10-16 用户：「內部和外部的速度可以调整一下，尽量让内部始终在外框里面」）----
  //   补**真实展开动画**的逐帧 dump。
  //   ⚠ 为什么必须补（我此前只有**收起**的真实逐帧序列）：
  //     上面 D37 的 namefade 序列虽然覆盖 p=0→1，但它是"动画器已停 + 直接传进度"，
  //     与产品实际走的路径在 `morphReversed` 上不同（D40 的注释已就此留痕）；
  //     而 D40 只 dump 了**收起**方向。⇒ "内容是否始终在外框内"在**展开**方向
  //     **没有任何真实逐帧证据**，而用户报的正是"内部跑出外框"。
  {
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.SetGrowAnimForTest(true);
    const bool started = widget.SetExpanded(true);   // 启动真实展开
    int col = 0;
    // ---- D53：逐帧记录"画面指纹 + 时刻"，用于**冻结守卫**（见下方 Check）----
    //   为什么必须按**画面**而不是进度：旧实现在 p=1.000 就把画面钉成终态，
    //   而 progress 仍在缓慢变化 ⇒ 只看 progress 会以为"动画还在动"。
    auto frameHash = [](const RenderSurface& s) -> unsigned long long {
      unsigned long long h = 1469598103934665603ULL;   // FNV-1a 64
      for (size_t i = 0; i < s.bgra.size(); ++i) { h ^= s.bgra[i]; h *= 1099511628211ULL; }
      h ^= (unsigned long long)s.w; h *= 1099511628211ULL;
      h ^= (unsigned long long)s.h; h *= 1099511628211ULL;
      return h;
    };
    std::vector<unsigned long long> hashes;
    std::vector<unsigned long long> ticks;
    std::vector<long long> intervals;
    unsigned long long prevTick = 0;
    bool hasPrevTick = false;
    while (widget.animating() && col < 200) {
      if (widget.TickAnimation()) {
        RenderSurface surf;
        const double pg = widget.animatorForTest().progress();
        if (widget.RenderToSurface(pg, &surf)) {
          const unsigned long long nowTick = GetTickCount64();
          hashes.push_back(frameHash(surf));
          ticks.push_back(nowTick);
          if (hasPrevTick) intervals.push_back((long long)(nowTick - prevTick));
          prevTick = nowTick;
          hasPrevTick = true;
          // ⚠⚠ 文件名带**进度千分位**（D48 修正）：原先只用帧序号 `p%03d`，
          //   于是"末帧"到底是**形变末帧**还是**静止帧**根本看不出来 —— 实测踩过：
          //   `Render()` 在 `p >= 0.999` 时**直接走静止路径**，所以 dump 的最后一帧
          //   （progress=1.0）不是形变路径；拿它去比"形变末帧 vs 静止态"等于**自己比自己**，
          //   差恒为 0 ⇒ 夹具撒谎、真差异被掩盖。带进度才挑得出真正的"最后一个形变帧"。
          wchar_t nm[80]{};
          swprintf_s(nm, L"expandframe-q%04d_i%03d.png", (int)(pg * 1000 + 0.5), col);
          if (Renderer::SavePng(dir + L"\\" + nm, surf)) ++col;
        }
      }
      Sleep(2);
    }
    widget.SetGrowAnimForTest(false);
    gate.Check(L"D46 真实展开动画逐帧 dump（≥10 帧，供包含性量测）", col >= 10,
          L"started=" + std::to_wstring(started ? 1 : 0) + L" frames=" + std::to_wstring(col));

    // ---- D53：**画面冻结守卫**（"硬停"的可判定形式；取代"只看平均间隔"）----
    //   ⚠ 为什么必须补（旧门禁为什么看不见这个缺陷）：
    //     既有的"流畅度"判据只钉**平均**发帧间隔（本文件下方那条 `≤14ms`），而它自己的
    //     注释里还写着"末尾那个 30~50ms 尖峰发生在 progress 已到 **1.01（画面已视觉静止）**
    //     之后 ⇒ 不可见" —— 那句话描述的**正是缺陷本身**：画面已与终态逐字节相同。
    //     平均间隔对此完全无感（帧照发，只是每帧一样）。
    //   ⚠ 判据为什么用"最长连续相同画面的**时长**"而不是"帧数"：
    //     探针循环带 Sleep+Png 落盘，帧率远低于产品（~20ms/帧），帧数不可比；时长可比。
    //   实测（双向）：
    //     · 旧实现（D52 基线落盘件）：25 个逐帧图中 **7 个**（p=1.000~1.015）与静止展开态
    //       sha256 完全相同，收起方向 **6/22** 帧相同 ⇒ 冻结段 ≈ **27.7%** 契约时长 ⇒ 报红；
    //     · 新实现：只有末 1~2 帧因亚像素变化而像素相同 ⇒ ≈2~5% ⇒ 绿。
    if (hashes.size() >= 5) {
      size_t bestLen = 1, bestStart = 0;
      size_t i = 0;
      while (i < hashes.size()) {
        size_t j = i + 1;
        while (j < hashes.size() && hashes[j] == hashes[i]) ++j;
        if (j - i > bestLen) { bestLen = j - i; bestStart = i; }
        i = j;
      }
      const unsigned long long runBegin = ticks[bestStart];
      const size_t afterRun = bestStart + bestLen;
      const unsigned long long runEnd =
          (afterRun < ticks.size()) ? ticks[afterRun] : ticks.back();
      const double runMs = (double)(runEnd - runBegin);
      const double contractMs = (double)widget.animatorForTest().durationMs();
      gate.Check(L"D53 画面冻结守卫：最长「连续相同画面」时长 ≤ 15% 契约时长",
            contractMs > 0.0 && runMs <= 0.15 * contractMs,
            L"最长相同画面 " + std::to_wstring(bestLen) + L" 帧 / " +
                std::to_wstring((int)runMs) + L"ms（契约 " + std::to_wstring((int)contractMs) +
                L"ms，容许 ≤" + std::to_wstring((int)(0.15 * contractMs)) +
                L"ms）；旧实现实测 27.7%（展开 p≥1.000 起 7 帧与终态逐字节相同）");
      // 发帧间隔的**分布**（不是平均值）—— D52 的教训："判断流畅必须看分布"。
      //   ⚠ 这里**只打印不判红**：目前没有一个"能按需复现的坏节拍"可供双向证明
      //     （D45 那条"按帧数循环"的回归是**均匀** 16.7ms，不是抖动），
      //     按本项目"永不失败的断言不许加"的纪律，先留分布给下一轮定阈值。
      if (!intervals.empty()) {
        std::vector<long long> sorted = intervals;
        std::sort(sorted.begin(), sorted.end());
        const long long p50 = sorted[sorted.size() / 2];
        const long long p90 = sorted[(size_t)(sorted.size() * 0.9)];
        gate.Row(L"     发帧间隔分布（诊断，未判红）：min=" + std::to_wstring(sorted.front()) +
            L"ms P50=" + std::to_wstring(p50) + L"ms P90=" + std::to_wstring(p90) +
            L"ms max=" + std::to_wstring(sorted.back()) + L"ms  n=" +
            std::to_wstring(sorted.size()) + L"（D52 实测摆幅 8.1~26.7ms ⇒ 见 KI-167）");
      }
    }
  }
  bool growing = (areas.size() == 5);
  for (size_t i = 1; i < areas.size() && growing; ++i) {
    if (!(areas[i] > areas[i - 1])) growing = false;
  }
  std::wstring list;
  for (size_t i = 0; i < areas.size(); ++i) {
    list += std::to_wstring(areas[i]);
    if (i + 1 < areas.size()) list += L" < ";
  }
  gate.Check(L"画布面积逐帧严格递增（窗口真的在长大，而非瞬跳终态）", growing, list);
  gate.Row(L"     面积：" + list);

  // ---- (e) 强断言：形变**起点**必须"看起来就是收起态" ----
  // 为什么补这一条（弱断言教训）：上面的"画布面积递增"在这种情况下**依然全绿** ——
  //   首版 p=0 帧其实是一张**空白图**（PNG 仅 144 字节，画布 95×95 面积最小），
  //   面积单调递增成立，但画面完全不对。这与 KI-013/074/080/082/088/092/102/105 同族：
  //   **"面积/尺寸变了"不等于"画面是对的"**。
  //   这里改用与画面直接相关的判据：**不透明像素数**必须与收起态基本一致。
  auto opaqueCount = [](const RenderSurface& s) -> long long {
    long long n = 0;
    for (size_t i = 3; i < s.bgra.size(); i += 4) {
      if (s.bgra[i] > 8) ++n;
    }
    return n;
  };
  widget.SetGrowAnimForTest(false);
  widget.SetExpanded(false);
  while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  RenderSurface ref;
  const long long refN = widget.RenderToSurface(1.0, &ref) ? opaqueCount(ref) : -1;
  widget.SetExpanded(true);
  while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  widget.SetGrowAnimForTest(true);
  RenderSurface p0;
  const long long p0N = widget.RenderToSurface(0.0, &p0) ? opaqueCount(p0) : -1;
  widget.SetGrowAnimForTest(false);
  const long long diff = (refN > 0 && p0N > 0) ? llabs(p0N - refN) : -1;
  gate.Check(L"形变起点(p=0)与收起态的不透明像素数一致（起点就是块本身，不是空白帧）",
        refN > 0 && p0N > 0 && diff >= 0 && diff * 100 <= refN * 8,
        L"收起态=" + std::to_wstring(refN) + L" p=0=" + std::to_wstring(p0N) +
            L" 偏差=" + std::to_wstring(diff) + L"（容许 ≤8%）");
  widget.SetGrowAnimForTest(true);
  RenderSurface p1;
  const long long p1N = widget.RenderToSurface(1.0, &p1) ? opaqueCount(p1) : -1;
  widget.SetGrowAnimForTest(false);
  RenderSurface expRef;
  widget.SetExpanded(true);
  while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  const long long expN = widget.RenderToSurface(1.0, &expRef) ? opaqueCount(expRef) : -1;
  gate.Check(L"形变终点(p=1)与展开态的不透明像素数一致（终点就是面板本身）",
        expN > 0 && p1N > 0 && llabs(p1N - expN) * 100 <= expN * 8,
        L"展开态=" + std::to_wstring(expN) + L" p=1=" + std::to_wstring(p1N));

  // ---- D53：过冲必须**真的画出来**（不是"数值上有过冲、画面上被夹掉"）----
  //   为什么必须补这条（本轮实测的缺陷本体）：
  //     旧实现在渲染侧把 `p ≥ 1` 夹成终态 ⇒ p=1.0 与 p=1.0152 出的是**同一张图**。
  //     逐帧 PNG sha256 实测（探针自己落盘的文件）：
  //       `expandframe-q1000/1003/1007/1011/1013/1014/1015`（7 帧，p=1.000~1.015）
  //       全部 == 静止展开态 `35C095283DBCC87E` —— 过冲**从未上屏**。
  //   判据两条（都对着画面，不看数值）：
  //     ① 过冲帧的位图必须**大于**终态帧（窗口等比外推：275 → 278）
  //     ② 两帧的重叠区像素必须有差异（内容随 mt 一起外推）
  {
    widget.SetGrowAnimForTest(true);
    RenderSurface endS, overS;
    const bool okEnd = widget.RenderToSurface(1.0, &endS);
    const bool okOver = widget.RenderToSurface(1.0152, &overS);
    long long pixDiff = -1;
    if (okEnd && okOver && endS.w > 0 && endS.h > 0 && overS.w > 0 && overS.h > 0) {
      const int cw = (endS.w < overS.w) ? endS.w : overS.w;
      const int chh = (endS.h < overS.h) ? endS.h : overS.h;
      pixDiff = 0;
      for (int yy = 0; yy < chh; ++yy) {
        for (int xx = 0; xx < cw; ++xx) {
          const size_t i = ((size_t)yy * (size_t)endS.w + (size_t)xx) * 4;
          const size_t j = ((size_t)yy * (size_t)overS.w + (size_t)xx) * 4;
          for (int k = 0; k < 4; ++k) {
            if (endS.bgra[i + k] != overS.bgra[j + k]) ++pixDiff;
          }
        }
      }
    }
    widget.SetGrowAnimForTest(false);
    gate.Check(L"D53 过冲**上屏**：p=1.0152 的位图大于终态（窗口真的外推了）",
          okEnd && okOver && overS.w > endS.w && overS.h > endS.h,
          L"p=1.0=" + std::to_wstring(endS.w) + L"x" + std::to_wstring(endS.h) + L" p=1.0152=" +
              std::to_wstring(overS.w) + L"x" + std::to_wstring(overS.h) +
              L"（旧实现两者相等 —— `p>=1 return to` + 渲染侧夹取）");
    gate.Check(L"D53 过冲**上屏**：过冲帧与终态帧的重叠区像素不同（内容也一起外推）",
          pixDiff > 0,
          L"重叠区差异字节=" + std::to_wstring(pixDiff) + L"（0 = 过冲被夹掉，画面完全一样）");
  }

  // ---- (f) 强断言：形变**全程容器连续**（KI-121 —— 这条此前完全空缺）----
  // 为什么必须补（独立复检实测）：KI-116 的修复（形变期抑制收起态容器 ⇒ 宣称"全程单一连续
  //   容器、无空白"）此前**没有任何断言守护** —— 把 morphSuppressContainer 关掉后，
  //   三支门禁 169/90/51 全绿，即该观感缺陷可被完整重新引入而无人察觉（KI-092/102 同族第十六次）。
  // 判据用**与画面直接相关**的量（照 (e) 的教训："面积/尺寸变了 ≠ 画面对了"）：
  //   ① **容器必须在场**（像素判据）：收起态块与面板都是**铺满窗口**的圆角容器 ⇒ 任一形变帧的
  //      **中段行两端边缘**必定不透明；只有"微预览 + 角标"而没有容器的帧在那里是透明的。
  //      实测（修复前）：p=2/5/10/15% 的 edgeMin 全为 **0**，而不透明像素由 4431 掉到 1611、
  //      到 p=20% 才弹回 26742 ⇒ "玻璃闪一下没了"（KI-124）。
  //   ② **容器必须唯一**（**接线判据**，不是像素判据）：⚠ 起初想用"沿对角线数亮带"，
  //      实测**不可用** —— 单容器的 p=30%/50% 帧也会数出 4~6 条（条目边框与文字同样在对角线上）。
  //      故改为读 Renderer 在**真正绘制容器的调用处**记下的审计：
  //        draws = 本帧画了几个容器；draws ≥ 2 时必须几何完全一致（同一个圆角矩形）。
  //   ③ 采样点必须落在**块权重非零**的区间（p ≤ 0.30）：p>0.30 时块趟权重为 0，
  //      "容器怎么画"在画面上**没有区别** —— 这正是当初"只看 p=0.5 定序帧看不出问题"的原因。
  //      ⚠ 采样**从 p=0.05 起**：p ≤ 0.02 是"端点保真区"（那一帧必须与收起态逐字节相同，
  //        容器就是**块自己的**圆角矩形、窗口比块宽 ⇒ 左右留白本来就是透明的），
  //        在那一段断言"窗口边缘不透明"是错的（首版就错在从 p=0.02 起采，误报 1 帧）。
  {
    widget.SetGrowAnimForTest(true);
    const double ps[] = {0.05, 0.10, 0.15, 0.20, 0.25, 0.30, 0.50};
    auto alphaAt = [](const RenderSurface& s, int px, int py) -> int {
      if (px < 0 || py < 0 || px >= s.w || py >= s.h) return -1;
      return (int)s.bgra[(size_t)((size_t)py * (size_t)s.w + (size_t)px) * 4 + 3];
    };
    auto opaqueOf = [](const RenderSurface& s) -> long long {
      long long n = 0;
      for (size_t i = 3; i < s.bgra.size(); i += 4) { if (s.bgra[i] > 8) ++n; }
      return n;
    };
    int noContainer = 0, minDraws = 99, frames = 0, dips = 0;
    long long prevOp = -1;
    std::wstring trace;
    for (double p : ps) {
      RenderSurface f;
      if (!widget.RenderToSurface(p, &f)) { ++noContainer; continue; }
      ++frames;
      const int midY = f.h / 2;
      int edgeMin = 255;
      for (int i = 0; i < 4; ++i) {
        const int a1 = alphaAt(f, i, midY);
        const int a2 = alphaAt(f, f.w - 1 - i, midY);
        if (a1 < edgeMin) edgeMin = a1;
        if (a2 < edgeMin) edgeMin = a2;
      }
      const int draws = widget.morphContainerDrawsForTest();
      const long long op = opaqueOf(f);
      if (draws < minDraws) minDraws = draws;
      // ---- D43：判据从"铺满（edgeMin）"改为"容器存在且够大" ----
      //   ⚠⚠ 原判据 `edgeMin < 20` 编码的是 **KI-124 时代的旧不变量**"容器必须铺满窗口"。
      //     D43 起容器按形变进度收敛到"收起态的块"（终点 == 静态收起态）⇒ **刻意不再铺满**
      //     （实测终点容器 49x76 vs 窗口 95x95）⇒ 继续用 edgeMin 会**假告警**
      //     （实测 7/7 帧报"缺容器"，而画面其实有容器）。
      //   ⇒ 新判据：**有绘制（draws ≥ 1）且容器覆盖足够面积**。面积用"不透明像素"判 ——
      //     它与容器大小同向，且不受"是否贴边"影响。
      //     阈值取窗口面积的 8%：远低于任何有形变意图的容器（实测各帧 op 都在
      //     1866..14240，而 95x95 窗口的 8% ≈ 722），又能抓住"容器整个消失"的回归。
      const long long area = (long long)f.w * (long long)f.h;
      const bool containerBig = area > 0 && op * 100 >= area * 8;
      if (!containerBig || draws < 1) ++noContainer;
      // ---- KI-177（D56）：原本这里还有 `if (draws >= 2 && !geomEq) ++multiGeom;` 与
      //   断言「形变全程容器唯一（两趟若都画容器，几何必须重合）」。两趟复合路径删除后，
      //   一帧结构性只画一个容器 ⇒ 该量恒为真、断言变成**永远绿**（KI-092 同族），已删除。
      //   容器"在场"仍由上面的像素判据 + `draws >= 1` 接线判据守着。
      // 内容量只增不减（KI-124 的主症状就是"先塌到 1/10 再弹回"：4431→1611→26742）
      if (prevOp >= 0 && op * 100 < prevOp * 99) ++dips;
      prevOp = op;
      wchar_t nm[64]{};
      swprintf_s(nm, L"morph-p%03d.png", (int)(p * 100 + 0.5));
      Renderer::SavePng(dir + L"\\" + nm, f);
      trace += L"p" + std::to_wstring((int)(p * 100 + 0.5)) + L"%[size=" +
               std::to_wstring(f.w) + L"x" + std::to_wstring(f.h) + L",op=" +
               std::to_wstring(op) + L",edgeMin=" + std::to_wstring(edgeMin) +
               L",draws=" + std::to_wstring(draws) + L"] ";
      // ⚠ KI-177（D56）：trace 里原先还打印 `geomEq=`（两趟容器几何是否重合）。
      //   两趟复合路径删除后该量不再存在（恒为"一帧一个容器"）⇒ 一并从 trace 去掉。
    }
    widget.SetGrowAnimForTest(false);
    gate.Row(L"     形变全程采样：" + trace);
    gate.Check(L"形变全程容器在场（不存在「无容器空白帧」）", noContainer == 0,
          L"缺容器帧数=" + std::to_wstring(noContainer) + L"/" + std::to_wstring(frames) +
              L" 最少 draws=" + std::to_wstring(minDraws));
    // ---- KI-177（D56）：`形变全程容器唯一（两趟若都画容器，几何必须重合）` **已删除** ----
    //   原因同上：两趟复合路径删除后该断言结构性恒绿（永远绿的夹具与永远失败的夹具同样危险）。
    gate.Check(L"形变全程内容量只增不减（不出现「先塌陷再弹回」）", dips == 0,
          L"出现回落的帧数=" + std::to_wstring(dips) + L"/" + std::to_wstring(frames));
  }

  // ---- D46（2026-10-16 用户：「內部和外部的速度可以调整一下，尽量让内部始终在外框里面」）----
  //   **内容必须始终落在窗口（外框）里面**，不允许贴边/越界。
  //   为什么要单列（此前**没有**任何"包含性"断言）：
  //     已有断言只覆盖 ①窗口矩形端点保真 ②内外**尺度**是否同步(geomEq/contentScale)
  //     ③容器在场与唯一 —— **没有一条**问"内容会不会跑出容器"。
  //
  //   ⚠⚠ 量什么（这里踩过一次，如实留痕）：
  //     我第一版用**像素**圈"玻璃容器"（低饱和不透明像素），结果被**图标的抗锯齿边缘**
  //     污染（那些边缘同样是低饱和）⇒ 容器 bbox 被撑到约等于内容 bbox ⇒ 越界被掩盖
  //     （像素法报"29 帧里只有 2 帧越出 2~3px"，而目视明显越出 —— **夹具撒谎**）。
  //     ⇒ 改走 KI-102 的招牌做法：**读渲染器在真正绘制容器那一行记下的几何**
  //       （`morphContainerAuditForTest`），内容仍用像素（图标/白字无歧义）。
  //
  //   ⚠ 为什么遍历**两端之间的细密采样**而不是只看关键帧：
  //     用户报的是"过程中"的现象；只采 p=0.25/0.5/0.75 会漏掉真正越界的那几帧。
  //     这里每 2% 采一帧（0.02→1.00，共 50 帧）。
  {
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.SetGrowAnimForTest(true);

    // 内容包围盒：高饱和（图标）∪ 近白（文字）。返回四边 + 是否找到内容。
    auto contentBox = [](const RenderSurface& s, int* l, int* t, int* r, int* b) -> bool {
      *l = s.w; *t = s.h; *r = -1; *b = -1;
      for (int y = 0; y < s.h; ++y) {
        for (int x = 0; x < s.w; ++x) {
          const size_t i = ((size_t)y * (size_t)s.w + (size_t)x) * 4;
          const int B = s.bgra[i + 0], G = s.bgra[i + 1], R = s.bgra[i + 2], A = s.bgra[i + 3];
          if (A <= 60) continue;
          const int mx = (R > G) ? (R > B ? R : B) : (G > B ? G : B);
          const int mn = (R < G) ? (R < B ? R : B) : (G < B ? G : B);
          const bool icon = (mx - mn) > 60;                       // 高饱和 = 图标
          const bool text = (A > 200 && R >= 248 && G >= 248 && B >= 248);   // 白字
          if (!icon && !text) continue;
          if (x < *l) *l = x;
          if (y < *t) *t = y;
          if (x > *r) *r = x;
          if (y > *b) *b = y;
        }
      }
      return (*r >= *l);
    };

    int worstMargin = 0;   // 语义 = **最大越出量**（≥0；0 表示全程未越出）
    double worstP = -1.0;
    int worstL = 0, worstT = 0, worstR = 0, worstB = 0, worstW = 0, worstH = 0;
    int samples = 0, empty = 0, noAudit = 0, violating = 0;
    std::wstring trace;
    for (int k = 1; k <= 50; ++k) {
      const double p = k / 50.0;
      widget.rendererForTest().ResetFrameAudit();   // 每帧先清审计，确保读到的是本帧
      RenderSurface f;
      if (!widget.RenderToSurface(p, &f)) continue;
      ++samples;
      const auto ca = widget.rendererForTest().morphContainerAuditForTest();
      if (!ca.valid) { ++noAudit; continue; }
      int l, t, r, b;
      if (!contentBox(f, &l, &t, &r, &b)) { ++empty; continue; }
      // 内容相对容器四边的**越出量**（正 = 越出容器）
      const int overL = (int)std::lround(ca.l) - l;
      const int overT = (int)std::lround(ca.t) - t;
      const int overR = r - (int)std::lround(ca.r);
      const int overB = b - (int)std::lround(ca.b);
      int over = overL;
      if (overT > over) over = overT;
      if (overR > over) over = overR;
      if (overB > over) over = overB;
      if (over > 0) ++violating;
      if (k % 5 == 0 || over > 0) {
        trace += L"p" + std::to_wstring((int)(p * 100 + 0.5)) + L"%[win=" +
                 std::to_wstring(f.w) + L" 容器=" + std::to_wstring((int)(ca.r - ca.l + 1)) +
                 L"x" + std::to_wstring((int)(ca.b - ca.t + 1)) + L" 内容=" +
                 std::to_wstring(r - l + 1) + L"x" + std::to_wstring(b - t + 1) +
                 L" 越出=" + std::to_wstring(overL) + L"/" + std::to_wstring(overT) + L"/" +
                 std::to_wstring(overR) + L"/" + std::to_wstring(overB) + L"] ";
      }
      if (over > worstMargin) {          // 复用 worstMargin 存"最大越出量"
        worstMargin = over; worstP = p;
        worstL = overL; worstT = overT; worstR = overR; worstB = overB;
        worstW = f.w; worstH = f.h;
      }
    }
    widget.SetGrowAnimForTest(false);
    gate.Row(L"     内容 vs 容器（每 2% 一帧，报「越出 > 0」与每 10%）：" + trace);
    // ⚠ 判据（用户：「尽量让内部始终在外框里面」）：**内容不得越出容器**。
    //   容差 0：这是几何包含关系，不是"差不多"。实测（修复前）最大越出 **29px**（p≈50%），
    //     12/50 帧越出 —— 目视就是"图标戳出玻璃框外"。
    gate.Check(L"D46 形变全程内容不越出容器（越出量 ≤ 0px，逐帧硬判据）",
          samples > 0 && violating == 0,
          L"越出帧数=" + std::to_wstring(violating) + L"/" + std::to_wstring(samples) +
              L" 最大越出=" + std::to_wstring(worstMargin) + L"px @ p=" +
              std::to_wstring((int)(worstP * 100 + 0.5)) + L"%（左" +
              std::to_wstring(worstL) + L" 上" + std::to_wstring(worstT) + L" 右" +
              std::to_wstring(worstR) + L" 下" + std::to_wstring(worstB) + L"）窗口=" +
              std::to_wstring(worstW) + L"x" + std::to_wstring(worstH));
    gate.Check(L"D46 包含性采样覆盖有效（无「找不到内容」的空帧）", empty == 0,
          L"空帧=" + std::to_wstring(empty) + L"/" + std::to_wstring(samples));
    // ---- D50：容器必须**落在窗口内**（不能左/上越出 0）----
    //   用户上报：「在右侧角落的缩放动画出现问题了」「左侧像被裁了一样」。
    //   机理（推断，本条用来证实）：容器在窗口坐标里画，若它的 left/top < 0，
    //   则左侧（含圆角）被窗口裁掉 ⇒ 看起来"左边被裁平了"。
    {
      widget.SetGrowAnimForTest(true);
      int worstOut = -9999; double worstP2 = -1;
      int wl = 0, wt = 0, wr = 0, wb = 0, ww = 0, wh = 0;
      for (int k = 1; k <= 50; ++k) {
        const double p = k / 50.0;
        widget.rendererForTest().ResetFrameAudit();
        RenderSurface f;
        if (!widget.RenderToSurface(p, &f)) continue;
        const auto ca = widget.rendererForTest().morphContainerAuditForTest();
        if (!ca.valid) continue;
        const int outL = (int)std::lround(-ca.l);
        const int outT = (int)std::lround(-ca.t);
        const int outR = (int)std::lround(ca.r - (f.w - 1));
        const int outB = (int)std::lround(ca.b - (f.h - 1));
        int o = outL; if (outT > o) o = outT; if (outR > o) o = outR; if (outB > o) o = outB;
        if (o > worstOut) { worstOut = o; worstP2 = p; wl = outL; wt = outT; wr = outR; wb = outB; ww = f.w; wh = f.h; }
      }
      widget.SetGrowAnimForTest(false);
      // 容差 **1px**：容器有 1px 描边（`DrawRoundedRectangle(..., 1.0f)`），它**跨在边界上**，
      //   向外那半像素会被算成"越出 1px"。实测修复后各边 ≤1px，而修复前左侧越出 **10px**。
      gate.Check(L"D50 形变全程容器落在窗口内（越出 ≤1px，含 1px 描边的半个像素）", worstOut <= 1,
            L"最大越出=" + std::to_wstring(worstOut) + L"px @ p=" +
                std::to_wstring((int)(worstP2 * 100 + 0.5)) + L"%（左" + std::to_wstring(wl) +
                L" 上" + std::to_wstring(wt) + L" 右" + std::to_wstring(wr) + L" 下" +
                std::to_wstring(wb) + L"）窗口=" + std::to_wstring(ww) + L"x" +
                std::to_wstring(wh) + L"（修复前左侧实测越出 10px）");
    }

    // ---- D65：容器轮廓在形变全程**连续**（圆角/边框不许跳）----
    //   用户口径（本轮原话）：「之前测试的时候会出现缩放过程中阴影过渡不自然，出现跳变现象」。
    //   阴影与描边都是**跟着容器轮廓**画的，所以"轮廓连续"是"过渡自然"的必要条件；
    //   而它恰好是可判定的：逐 1% 采样容器矩形与半径，相邻帧变化必须有界。
    //   ⚠ 为什么判"相邻帧步长"而不是"与解析式对比"：解析式会随实现口径改（等比→逐轴就改过一次），
    //     而"不许跳"是与口径无关的契约 —— 换成任何插值都必须成立。
    //   ⚠ 能抓到的缺陷类型：半径从"面板圆角"直接切到"块圆角"（漏插值）、
    //     容器在收敛/非收敛两条分支之间单位用错（DIP vs px，120dpi 下差 8px）、
    //     容器矩形由整数取整导致末段台阶。
    {
      widget.SetGrowAnimForTest(true);
      double prevRad = -1.0;
      double maxDR = 0.0, maxRP = -1.0;
      int prevW = 0, prevH = 0;
      int maxDW = 0, maxDH = 0;
      double maxDWP = -1.0, maxDHP = -1.0;
      int jumpPrevW = 0, jumpW = 0;
      int frames = 0;
      RenderSurface f;
      for (int k = 0; k <= 100; ++k) {
        const double p = k / 100.0;
        widget.rendererForTest().ResetFrameAudit();
        if (!widget.RenderToSurface(p, &f)) continue;
        const auto ca = widget.rendererForTest().morphContainerAuditForTest();
        if (!ca.valid) continue;
        const double rad = (double)ca.rx;
        const int cw = (int)std::lround(ca.r - ca.l);
        const int chh = (int)std::lround(ca.b - ca.t);
        if (frames > 0) {
          const double dR = std::fabs(rad - prevRad);
          if (dR > maxDR) { maxDR = dR; maxRP = p; }
          if (std::abs(cw - prevW) > maxDW) {
            maxDW = std::abs(cw - prevW); maxDWP = p; jumpPrevW = prevW; jumpW = cw;
          }
          if (std::abs(chh - prevH) > maxDH) { maxDH = std::abs(chh - prevH); maxDHP = p; }
        }
        prevRad = rad;
        prevW = cw;
        prevH = chh;
        ++frames;
      }
      widget.SetGrowAnimForTest(false);
      gate.Check(L"D65 容器圆角全程连续（相邻 1% 帧半径变化 ≤1px；漏插值/单位切换 ⇒ 红）",
            frames >= 50 && maxDR <= 1.0,
            L"最大跳变=" + std::to_wstring(maxDR) + L"px @ p=" +
                std::to_wstring((int)(maxRP * 100 + 0.5)) + L"%，采样=" +
                std::to_wstring(frames) + L" 帧");
      gate.Check(L"D65 容器尺寸全程连续（相邻 1% 帧宽高变化 ≤8px；整数台阶/分支切换 ⇒ 红）",
            frames >= 50 && maxDW <= 8 && maxDH <= 8,
            L"最大 Δw=" + std::to_wstring(maxDW) + L"px @p=" +
                std::to_wstring((int)(maxDWP * 100 + 0.5)) + L"%（" +
                std::to_wstring(jumpPrevW) + L"→" + std::to_wstring(jumpW) + L"），Δh=" +
                std::to_wstring(maxDH) + L"px @p=" +
                std::to_wstring((int)(maxDHP * 100 + 0.5)) + L"%，采样=" +
                std::to_wstring(frames) + L" 帧");
    }

    // ---- D51（2026-10-16 用户：「你要亲自去右侧角落尝试」）----
    //   真的把挂件**拖到工作区右侧**，再在**那个位置**跑一次真实展开动画并逐帧量测。
    //   为什么必须真拖：前面所有动画断言都在**不贴边**的位置跑（`anchor≈(200,200)`），
    //   而贴边会触发 `LayoutEngine` 的 clamp —— clamp 把**面板中心**推离块中心
    //   （代码注释称"用户已确认接受的 B′ 退化形态：从角落向外长大"），
    //   于是"窗口 == 面板"这个前提在动画中段**不成立**。不贴边的夹具测不到这一类问题。
    {
      const HWND h = widget.hwnd();
      auto lParamFor = [&](POINT sc) {
        POINT c = sc; ScreenToClient(h, &c);
        return (LPARAM)(((unsigned short)(unsigned short)c.y << 16) | (unsigned short)c.x);
      };
      auto pump = [&](int ms) {
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < (DWORD)ms) {
          MSG m{};
          while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m); DispatchMessageW(&m);
          }
          Sleep(4);
        }
      };
      // 先收起到稳定态
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.SetGrowAnimForTest(false);
      const RECT wr0 = widget.rect();
      const POINT iconPt{(wr0.left + wr0.right) / 2, (wr0.top + wr0.bottom) / 2};
      const RECT wa = mf::WorkAreaForPoint(iconPt);
      // 拖到工作区最右侧（留 4px，确保是"贴右边"而不是越界）
      const POINT drop{wa.right - 4, iconPt.y};
      PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor(iconPt));
      pump(30);
      PostMessageW(h, WM_MOUSEMOVE, MK_LBUTTON,
                   lParamFor(POINT{iconPt.x + 60, iconPt.y}));   // 越过拖动阈值
      pump(30);
      PostMessageW(h, WM_MOUSEMOVE, MK_LBUTTON, lParamFor(drop));
      pump(40);
      PostMessageW(h, WM_LBUTTONUP, 0, lParamFor(drop));
      pump(80);
      const auto LR = widget.layout();
      const RECT wrR = widget.rect();
      gate.Row(L"     右侧角落：work=(0,0)-(" + std::to_wstring(wa.right) + L"," +
          std::to_wstring(wa.bottom) + L") 窗口=" + RectStr(wrR) + L" panel=" +
          RectStr(LR.panel) + L" clamp(LTRB)=" + std::to_wstring(LR.clampedL ? 1 : 0) +
          std::to_wstring(LR.clampedT ? 1 : 0) + std::to_wstring(LR.clampedR ? 1 : 0) +
          std::to_wstring(LR.clampedB ? 1 : 0));
      // 在右侧角落跑真实展开动画：逐帧量"容器/内容是否越出窗口左边界"
      widget.SetGrowAnimForTest(true);
      int worstOutL = -9999, worstOutR = -9999, worstOutT = -9999, worstOutB = -9999;
      int worstConL = -9999, worstConR = -9999, worstConT = -9999, worstConB = -9999;
      double atP = -1.0, atConP = -1.0;
      int nF = 0;
      for (int k = 1; k <= 50; ++k) {
        const double p = k / 50.0;
        widget.rendererForTest().ResetFrameAudit();
        RenderSurface f;
        if (!widget.RenderToSurface(p, &f)) continue;
        ++nF;
        const auto ca = widget.rendererForTest().morphContainerAuditForTest();
        if (!ca.valid) continue;
        const int oL = (int)std::lround(-ca.l);
        const int oT = (int)std::lround(-ca.t);
        const int oR = (int)std::lround(ca.r - (f.w - 1));
        const int oB = (int)std::lround(ca.b - (f.h - 1));
        if (oL > worstOutL) worstOutL = oL;
        if (oR > worstOutR) worstOutR = oR;
        if (oT > worstOutT) worstOutT = oT;
        if (oB > worstOutB) worstOutB = oB;
        if (oL > 0 && atP < 0) atP = p;
        // ---- 内容（图标 ∪ 白字）是否越出窗口 ----
        //   ⚠ 必须单独量：容器被夹回窗口**不等于**内容也在窗口内 ——
        //     "名称终点位置用面板格坐标（只在 t=1 成立）"这个问题就落在**文字**上。
        int cL = 1 << 30, cT = 1 << 30, cR = -1, cB = -1;
        // ⚠ D56（KI-176）：循环变量原名 y/x，与外层同名（C4456 遮蔽）⇒ 改名 sy/sx。
        for (int sy = 0; sy < f.h; ++sy) {
          for (int sx = 0; sx < f.w; ++sx) {
            const size_t q = ((size_t)sy * (size_t)f.w + (size_t)sx) * 4;
            const int B = f.bgra[q + 0], G = f.bgra[q + 1], R = f.bgra[q + 2], A = f.bgra[q + 3];
            if (A <= 60) continue;
            const int mx = (R > G) ? (R > B ? R : B) : (G > B ? G : B);
            const int mn = (R < G) ? (R < B ? R : B) : (G < B ? G : B);
            if (!((mx - mn) > 60 || (A > 128 && R >= 235 && G >= 235 && B >= 235))) continue;
            if (sx < cL) cL = sx;
            if (sy < cT) cT = sy;
            if (sx > cR) cR = sx;
            if (sy > cB) cB = sy;
          }
        }
        if (cR >= 0) {
          const int kL = -cL, kT = -cT, kR = cR - (f.w - 1), kB = cB - (f.h - 1);
          if (kL > worstConL) { worstConL = kL; atConP = p; }
          if (kT > worstConT) worstConT = kT;
          if (kR > worstConR) worstConR = kR;
          if (kB > worstConB) worstConB = kB;
        }
      }
      widget.SetGrowAnimForTest(false);
      gate.Row(L"     右侧角落展开：采样=" + std::to_wstring(nF) + L" 容器越窗 左=" +
          std::to_wstring(worstOutL) + L" 上=" + std::to_wstring(worstOutT) + L" 右=" +
          std::to_wstring(worstOutR) + L" 下=" + std::to_wstring(worstOutB) +
          L"px（>0 表示被窗口裁掉）");
      gate.Row(L"     右侧角落展开：**内容**(图标∪白字) 越窗 左=" + std::to_wstring(worstConL) +
          L" 上=" + std::to_wstring(worstConT) + L" 右=" + std::to_wstring(worstConR) +
          L" 下=" + std::to_wstring(worstConB) + L"px（>0 表示内容被裁；首帧越左 p=" +
          std::to_wstring((int)(atConP * 100 + 0.5)) + L"%）");
      // ⚠ 判据：在**贴右边**的位置，容器与内容都不得越出窗口（左边界尤甚 —— 用户报的"像被裁了"）。
      gate.Check(L"D51 右侧角落：形变全程容器不越出窗口（左边界尤甚）",
            nF > 0 && worstOutL <= 1 && worstOutT <= 1 && worstOutR <= 1 && worstOutB <= 1,
            L"采样=" + std::to_wstring(nF) + L" 越窗 左=" + std::to_wstring(worstOutL) +
                L" 上=" + std::to_wstring(worstOutT) + L" 右=" + std::to_wstring(worstOutR) +
                L" 下=" + std::to_wstring(worstOutB) + L"px（首帧越左 p=" +
                std::to_wstring((int)(atP * 100 + 0.5)) + L"%）窗口=" + RectStr(wrR));
      gate.Check(L"D51 右侧角落：形变全程**内容**不越出窗口（贴边时文字易被裁）",
            nF > 0 && worstConL <= 1 && worstConT <= 1 && worstConR <= 1 && worstConB <= 1,
            L"内容越窗 左=" + std::to_wstring(worstConL) + L" 上=" + std::to_wstring(worstConT) +
                L" 右=" + std::to_wstring(worstConR) + L" 下=" + std::to_wstring(worstConB) +
                L"px（首帧越左 p=" + std::to_wstring((int)(atConP * 100 + 0.5)) + L"%）");
    }
    gate.Check(L"D46 每帧都能读到容器几何审计（不是「没画容器」）", noAudit == 0,
          L"无审计帧=" + std::to_wstring(noAudit) + L"/" + std::to_wstring(samples));
  }

  // ---- 2026-12-29：非 3×3 缩放不跨行重排 + 第 10 项起形变期即出现回归 ----
  {
    auto saveSolidIcon = [&](const std::wstring& path, uint8_t r, uint8_t g, uint8_t b) {
      RenderSurface s;
      s.w = 64;
      s.h = 64;
      s.bgra.resize((size_t)s.w * (size_t)s.h * 4u, 0);
      for (int iy = 4; iy < 60; ++iy) {
        for (int ix = 4; ix < 60; ++ix) {
          const size_t q = ((size_t)iy * (size_t)s.w + (size_t)ix) * 4u;
          s.bgra[q + 0] = b;
          s.bgra[q + 1] = g;
          s.bgra[q + 2] = r;
          s.bgra[q + 3] = 255;
        }
      }
      return Renderer::SavePng(path, s);
    };
    const std::wstring redPng = dir + L"\\morph-solid-red.png";
    const std::wstring greenPng = dir + L"\\morph-solid-green.png";
    const std::wstring bluePng = dir + L"\\morph-solid-blue.png";
    const bool iconsSaved = saveSolidIcon(redPng, 250, 20, 20) &&
                            saveSolidIcon(greenPng, 20, 220, 40) &&
                            saveSolidIcon(bluePng, 20, 80, 255);
    const RECT work = WorkAreaForPoint(POINT{0, 0});
    const int cx = (work.left + work.right) / 2 - 48;
    const int cy = (work.top + work.bottom) / 2 - 48;
    FolderWindow non3;
    const bool created = iconsSaved && non3.Create(GetModuleHandleW(nullptr), cx, cy);
    if (created) {
      non3.animatorForTest().SetAnimationsEnabledForTest(false);
      non3.SetIconResolver([&](const std::wstring& key) -> std::wstring {
        if (key == L"red") return redPng;
        if (key == L"blue") return bluePng;
        return greenPng;
      });
      auto makeItems = [](int count) {
        std::vector<FolderWindow::Item> list;
        list.reserve((size_t)count);
        for (int i = 0; i < count; ++i) {
          FolderWindow::Item it;
          it.name = L"项" + std::to_wstring(i + 1);
          it.entryPath = (i == 3) ? L"red" : ((i >= 9) ? L"blue" : L"green");
          list.push_back(std::move(it));
        }
        return list;
      };
      auto countBlue = [](const RenderSurface& s) -> int {
        int c = 0;
        for (size_t q = 0; q + 3 < s.bgra.size(); q += 4) {
          if (s.bgra[q + 3] > 128 && s.bgra[q + 0] > 180 && s.bgra[q + 2] < 90 &&
              s.bgra[q + 1] < 150) {
            ++c;
          }
        }
        return c;
      };
      auto opaqueOf = [](const RenderSurface& s) -> long long {
        long long c = 0;
        for (size_t q = 3; q < s.bgra.size(); q += 4) {
          if (s.bgra[q] > 8) ++c;
        }
        return c;
      };

      // --- 4×4（16 项）---
      non3.SetGrid(GridSpec{4, 4});
      non3.SetItems(makeItems(16));
      non3.SetExpanded(false);
      RenderSurface colRef4, expRef4;
      const long long colOp = non3.RenderToSurface(1.0, &colRef4) ? opaqueOf(colRef4) : -1;
      non3.SetExpanded(true);
      const long long expOp = non3.RenderToSurface(1.0, &expRef4) ? opaqueOf(expRef4) : -1;

      non3.SetGrowAnimForTest(true);
      RenderSurface f0, f50, f100, fOver;
      const long long p0Op = non3.RenderToSurface(0.0, &f0) ? opaqueOf(f0) : -1;
      const bool ok50 = non3.RenderToSurface(0.50, &f50);
      const auto ca50 = non3.rendererForTest().morphContainerAuditForTest();
      const long long p1Op = non3.RenderToSurface(1.0, &f100) ? opaqueOf(f100) : -1;
      const bool okOver = non3.RenderToSurface(1.0152, &fOver);

      const int blue50 = ok50 ? countBlue(f50) : 0;
      const int blueOver = okOver ? countBlue(fOver) : 0;

      // 第 4 项（索引 3，纯红）在 4×4 的 (col=3, row=0)，p=0.50 应保持在容器右上象限而不跨行飞向左中
      long long redSumX = 0, redSumY = 0;
      int redCnt = 0;
      if (ok50) {
        for (int sy = 0; sy < f50.h; ++sy) {
          for (int sx = 0; sx < f50.w; ++sx) {
            const size_t q = ((size_t)sy * (size_t)f50.w + (size_t)sx) * 4u;
            if (f50.bgra[q + 3] > 128 && f50.bgra[q + 2] > 180 && f50.bgra[q + 1] < 90 &&
                f50.bgra[q + 0] < 90) {
              redSumX += sx;
              redSumY += sy;
              ++redCnt;
            }
          }
        }
      }
      const double cW50 = ca50.valid ? (double)(ca50.r - ca50.l) : 0.0;
      const double cH50 = ca50.valid ? (double)(ca50.b - ca50.t) : 0.0;
      const double redNormX = (redCnt > 0 && cW50 > 1.0)
                                  ? ((double)redSumX / (double)redCnt - (double)ca50.l) / cW50
                                  : -1.0;
      const double redNormY = (redCnt > 0 && cH50 > 1.0)
                                  ? ((double)redSumY / (double)redCnt - (double)ca50.t) / cH50
                                  : -1.0;

      // 4×4 全程连续性 & D46/D50 包含性
      double prevR4 = -1.0, maxDR4 = 0.0;
      int prevW4 = 0, prevH4 = 0, maxDW4 = 0, maxDH4 = 0, worstWinOut4 = -999, worstConOver4 = 0;
      int nFrames4 = 0;
      for (int k = 0; k <= 50; ++k) {
        const double p = k / 50.0;
        non3.rendererForTest().ResetFrameAudit();
        RenderSurface f;
        if (!non3.RenderToSurface(p, &f)) continue;
        const auto ca = non3.rendererForTest().morphContainerAuditForTest();
        if (!ca.valid) continue;
        const int cw = (int)std::lround(ca.r - ca.l);
        const int chh = (int)std::lround(ca.b - ca.t);
        if (nFrames4 > 0) {
          maxDR4 = (std::max)(maxDR4, std::fabs((double)ca.rx - prevR4));
          maxDW4 = (std::max)(maxDW4, std::abs(cw - prevW4));
          maxDH4 = (std::max)(maxDH4, std::abs(chh - prevH4));
        }
        prevR4 = (double)ca.rx;
        prevW4 = cw;
        prevH4 = chh;
        ++nFrames4;
        const int wo = (std::max)({(int)std::lround(-ca.l), (int)std::lround(-ca.t),
                                   (int)std::lround(ca.r - (f.w - 1)),
                                   (int)std::lround(ca.b - (f.h - 1))});
        if (wo > worstWinOut4) worstWinOut4 = wo;
        if (k >= 1 && k <= 49) {
          for (int sy = 0; sy < f.h; ++sy) {
            for (int sx = 0; sx < f.w; ++sx) {
              const size_t q = ((size_t)sy * (size_t)f.w + (size_t)sx) * 4u;
              const int B = f.bgra[q + 0], G = f.bgra[q + 1], R = f.bgra[q + 2], A = f.bgra[q + 3];
              if (A <= 80) continue;
              const int mx = (std::max)({R, G, B});
              const int mn = (std::min)({R, G, B});
              if ((mx - mn) <= 80) continue;
              const int ov = (std::max)({(int)std::floor(ca.l) - sx, (int)std::floor(ca.t) - sy,
                                         sx - (int)std::ceil(ca.r), sy - (int)std::ceil(ca.b)});
              if (ov > worstConOver4) worstConOver4 = ov;
            }
          }
        }
      }
      non3.SetGrowAnimForTest(false);

      gate.Check(L"4×4 形变中段(p=0.50)第 10~16 项已同步可见（不再等动画结束才出现）",
            ok50 && blue50 >= 200,
            L"蓝色像素(i>=9)=" + std::to_wstring(blue50) + L"（旧实现因 i<9 截断恒为 0）");
      gate.Check(L"4×4 过冲帧(p=1.0152)第 10~16 项持续可见（无过冲闪烁消失）",
            okOver && blueOver >= 400,
            L"过冲蓝色像素(i>=9)=" + std::to_wstring(blueOver));
      gate.Check(L"4×4 形变中段(p=0.50)第 4 项保持右上象限（不跨行重排飞向左中）",
            redCnt >= 30 && redNormX > 0.68 && redNormY < 0.35,
            L"红像素=" + std::to_wstring(redCnt) + L" 归一化质心=(" +
                std::to_wstring(redNormX) + L"," + std::to_wstring(redNormY) + L")");
      gate.Check(L"4×4 形变全程满足 D46/D50/D65 容器包含性与尺寸圆角连续",
            nFrames4 >= 45 && worstWinOut4 <= 1 && worstConOver4 <= 1 && maxDR4 <= 2.0 &&
                maxDW4 <= 20 && maxDH4 <= 20,
            L"帧=" + std::to_wstring(nFrames4) + L" 越窗=" + std::to_wstring(worstWinOut4) +
                L" 越容器=" + std::to_wstring(worstConOver4) + L" Δr=" + std::to_wstring(maxDR4) +
                L" Δw=" + std::to_wstring(maxDW4) + L" Δh=" + std::to_wstring(maxDH4));
      gate.Check(L"4×4 形变两端点(p=0/p=1)与静态收起/展开态像素一致",
            colOp > 0 && p0Op > 0 && expOp > 0 && p1Op > 0 &&
                llabs(p0Op - colOp) * 100 <= colOp * 8 &&
                llabs(p1Op - expOp) * 100 <= expOp * 8,
            L"收起=" + std::to_wstring(colOp) + L"/p0=" + std::to_wstring(p0Op) +
                L" 展开=" + std::to_wstring(expOp) + L"/p1=" + std::to_wstring(p1Op));

      // 收起首帧（p=0.0, morphReversed=true）必须逐值贴合静态展开态，不许瞬间闪缩成收起块再弹回
      non3.SetExpanded(true);
      non3.rendererForTest().ResetFrameAudit();
      RenderSurface expStat;
      const bool okExpStat = non3.RenderToSurface(1.0, &expStat);
      const auto caExpStat = non3.rendererForTest().morphContainerAuditForTest();
      non3.animatorForTest().SetAnimationsEnabledForTest(true);
      non3.SetExpanded(false);   // anim_.running() && kind == Collapse
      non3.rendererForTest().ResetFrameAudit();
      RenderSurface fCol0, fCol02;
      const bool okCol0 = non3.RenderToSurface(0.0, &fCol0);
      const auto caCol0 = non3.rendererForTest().morphContainerAuditForTest();
      const int blueCol0 = okCol0 ? countBlue(fCol0) : 0;
      non3.rendererForTest().ResetFrameAudit();
      const bool okCol02 = non3.RenderToSurface(0.02, &fCol02);
      const auto caCol02 = non3.rendererForTest().morphContainerAuditForTest();
      non3.animatorForTest().Stop();
      non3.animatorForTest().SetAnimationsEnabledForTest(false);
      const double expW0 = caExpStat.valid ? (double)(caExpStat.r - caExpStat.l) : 0.0;
      const double expH0 = caExpStat.valid ? (double)(caExpStat.b - caExpStat.t) : 0.0;
      const double col0W = caCol0.valid ? (double)(caCol0.r - caCol0.l) : 0.0;
      const double col0H = caCol0.valid ? (double)(caCol0.b - caCol0.t) : 0.0;
      const double col02W = caCol02.valid ? (double)(caCol02.r - caCol02.l) : 0.0;
      const double col02H = caCol02.valid ? (double)(caCol02.b - caCol02.t) : 0.0;
      gate.Check(L"4×4 收起首帧(p=0, reversed)与静态展开无跳变且第 10~16 项不闪消",
            okExpStat && okCol0 && okCol02 && caExpStat.valid && caCol0.valid && caCol02.valid &&
                std::fabs(col0W - expW0) <= 2.0 && std::fabs(col0H - expH0) <= 2.0 &&
                std::fabs((double)caCol0.rx - (double)caExpStat.rx) <= 1.0 &&
                std::fabs(col02W - col0W) <= 20.0 && std::fabs(col02H - col0H) <= 20.0 &&
                blueCol0 >= 400,
            L"静态=" + std::to_wstring((int)std::lround(expW0)) + L"x" +
                std::to_wstring((int)std::lround(expH0)) + L" r=" + std::to_wstring(caExpStat.rx) +
                L" 首帧=" + std::to_wstring((int)std::lround(col0W)) + L"x" +
                std::to_wstring((int)std::lround(col0H)) + L" r=" + std::to_wstring(caCol0.rx) +
                L" p0.02=" + std::to_wstring((int)std::lround(col02W)) + L"x" +
                std::to_wstring((int)std::lround(col02H)) + L" blue0=" + std::to_wstring(blueCol0));

      // --- 3×4（12 项，同 3 列超 9 项）---
      non3.SetGrid(GridSpec{3, 4});
      non3.SetItems(makeItems(12));
      non3.SetExpanded(true);
      non3.SetGrowAnimForTest(true);
      RenderSurface f34;
      const bool ok34 = non3.RenderToSurface(0.50, &f34);
      const int blue34 = ok34 ? countBlue(f34) : 0;
      double prevR34 = -1.0, maxDR34 = 0.0;
      int prevW34 = 0, prevH34 = 0, maxDW34 = 0, maxDH34 = 0, nFrames34 = 0;
      for (int k = 0; k <= 50; ++k) {
        const double p = k / 50.0;
        non3.rendererForTest().ResetFrameAudit();
        RenderSurface f;
        if (!non3.RenderToSurface(p, &f)) continue;
        const auto ca = non3.rendererForTest().morphContainerAuditForTest();
        if (!ca.valid) continue;
        const int cw = (int)std::lround(ca.r - ca.l);
        const int chh = (int)std::lround(ca.b - ca.t);
        if (nFrames34 > 0) {
          maxDR34 = (std::max)(maxDR34, std::fabs((double)ca.rx - prevR34));
          maxDW34 = (std::max)(maxDW34, std::abs(cw - prevW34));
          maxDH34 = (std::max)(maxDH34, std::abs(chh - prevH34));
        }
        prevR34 = (double)ca.rx;
        prevW34 = cw;
        prevH34 = chh;
        ++nFrames34;
      }
      non3.SetGrowAnimForTest(false);
      gate.Check(L"3×4 形变中段(p=0.50)第 10~12 项已同步可见且容器连续",
            ok34 && blue34 >= 120 && nFrames34 >= 45 && maxDR34 <= 2.0 && maxDW34 <= 20 &&
                maxDH34 <= 20,
            L"蓝色像素(i>=9)=" + std::to_wstring(blue34) + L" Δr=" + std::to_wstring(maxDR34) +
                L" Δw=" + std::to_wstring(maxDW34) + L" Δh=" + std::to_wstring(maxDH34));
      non3.Destroy();
    } else {
      gate.Check(L"4×4 形变中段(p=0.50)第 10~16 项已同步可见（不再等动画结束才出现）", false, L"夹具创建失败");
      gate.Check(L"4×4 过冲帧(p=1.0152)第 10~16 项持续可见（无过冲闪烁消失）", false, L"夹具创建失败");
      gate.Check(L"4×4 形变中段(p=0.50)第 4 项保持右上象限（不跨行重排飞向左中）", false, L"夹具创建失败");
      gate.Check(L"4×4 形变全程满足 D46/D50/D65 容器包含性与尺寸圆角连续", false, L"夹具创建失败");
      gate.Check(L"4×4 形变两端点(p=0/p=1)与静态收起/展开态像素一致", false, L"夹具创建失败");
      gate.Check(L"4×4 收起首帧(p=0, reversed)与静态展开无跳变且第 10~16 项不闪消", false, L"夹具创建失败");
      gate.Check(L"3×4 形变中段(p=0.50)第 10~12 项已同步可见且容器连续", false, L"夹具创建失败");
    }
  }
}
}  // namespace mf::probe
