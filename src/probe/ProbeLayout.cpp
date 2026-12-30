// MacFolder · probe/ProbeLayout.cpp
// B4 切片 1 探针：`--test-layout=<目录>`
//
// 为什么先做它：B4 的验收里 A18（边缘避让矩阵）与 A3/A12 的**前置条件**全是几何量。
// 几何是纯计算 → 可以做成**可判定的表**（每条断言两端可反证），不必等 GPU/动画就绪。
// 这样"面板贴边是否完整可见"这类结论不再依赖人眼看截图。
//
// 口径：探针 **退出码有意义** —— 全部断言通过 → 0；任一断言不通过 → 2（与 probe-icons
// "跑完即 0，结论看表"不同：本探针的结论本身就是可判定的对错）。
// 内含**负向自证**：故意用错误的期望值跑一遍断言函数，必须报红 —— 否则断言函数本身不可信
// （门禁 0：永远绿的夹具与永远红的夹具同样危险）。

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"
#include "ui/LayoutEngine.h"

namespace mf {
namespace {

probe::Gate g_gate(L"layout");
std::wstring& g_table = g_gate.table;
int& g_checks = g_gate.checks;
int& g_bad = g_gate.bad;
using probe::MakeRect;
using probe::RectStr;

void Row(const std::wstring& s) { g_gate.Row(s); }

void Check(const wchar_t* name, bool cond, const std::wstring& detail) {
  g_gate.Check(name, cond, detail);
}

// ---- 真实显示器工作区（规则②/⑤用）----
struct MonitorInfoLite {
  RECT work{};
  RECT full{};
  bool primary = false;
};
std::vector<MonitorInfoLite> EnumMonitors() {
  std::vector<MonitorInfoLite> v;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* out = reinterpret_cast<std::vector<MonitorInfoLite>*>(lp);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hm, &mi)) {
          MonitorInfoLite m;
          m.work = mi.rcWork;
          m.full = mi.rcMonitor;
          m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
          out->push_back(m);
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&v));
  return v;
}

}  // namespace

int RunTestLayout(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();

  Log::Info(L"test-layout 开始，输出目录: " + outDir +
            (injectBreak ? L"（**破坏模式**：期望值被故意改错，用于证明判定表会红）" : L""));
  g_table += L"# B4 test-layout 判定表\n";
  g_table += L"# 口径: UI-v3 §6（尺寸/空态/翻转）+ 设计-v4 §3（边缘避让矩阵）+ §7.7（分页/DPI）\n";
  if (injectBreak) {
    g_table += L"# ⚠ 破坏模式：3x3 面板宽的期望值被 +1 —— 本表**必须**报 FAIL 且进程 exit≠0\n";
  }

  const int dpi96 = 96;
  // 合成工作区：与真机无关，保证判定表在任何机器上逐字可复现
  const RECT work = MakeRect(0, 0, 1920, 1040);
  const RECT anchorCenter = MakeRect(800, 400, 96, 96);

  // ================= ① 尺寸契约（验收 3） =================
  // ⚠⚠ 2026-10-16（D36 轮）**修正陈旧期望**：D33 之后格边长 S = kTileStepDip（不再跟桌面网格走），
  //   面板 = 2M + n×S，其中 M = max(kPadMinDip, ⌈(S − **内容块高**)/2⌉)（内容块 = 图标+间隙+一行名称）。
  //   本段原先硬写 D32 之前的 DIP 值（324/336/424…），在 D33 落地后**一直报红**（21 条），
  //   属"断言没跟着契约改"，不是被测代码坏 —— 这里按现行契约重写期望（仍在夹具内独立手算，
  //   不调被测函数，保持可反证性）。
  Row(L"\n## ① 面板/包围盒尺寸（契约等式断言，DIP）");
  {
    // 现行契约（DIP，dpi=96 ⇒ 1 DIP = 1 px）：
    //   M = max(8, ⌈(S − 内容块高)/2⌉)；内容块高 = 48(图标) + 4(间隙) + 14(一行名称) = 66
    //   仅用于**锚定**感知；真正的判据是"面板 == 2M + n×S"这条等式。
    auto expPanelDip = [](int cols, int rows) {
      const int S = LayoutEngine::kTileStepDip;                     // DIP
      const int contentH = LayoutEngine::kIconDip + LayoutEngine::kContentNameGapDip +
                           LayoutEngine::kContentNameLineDip;
      int ref = (contentH < S) ? contentH : S;
      int M = (S - ref + 1) / 2;
      if (M < LayoutEngine::kPadMinDip) M = LayoutEngine::kPadMinDip;
      return std::pair<int, int>{2 * M + cols * S, 2 * M + rows * S};
    };
    struct GridCase { int cols, rows, items, expPerPage; };
    const GridCase gcs[] = {
        {3, 3, 9, 9},
        {4, 4, 16, 16},
        {5, 4, 20, 20},
    };
    for (int gi = 0; gi < 3; ++gi) {
      const auto& c = gcs[gi];
      LayoutInput in;
      in.grid = GridSpec{c.cols, c.rows};
      in.itemCount = c.items;
      in.anchor = anchorCenter;
      in.workArea = work;
      in.dpi = dpi96;
      in.graphicPx = 48;
      LayoutResult r = LayoutEngine::Compute(in);
      const auto exp = expPanelDip(c.cols, c.rows);
      // 门禁 0：破坏模式下把第一条的期望宽度改错 1 DIP —— 判定表**必须**因此报红
      const int expW = (injectBreak && gi == 0) ? exp.first + 1 : exp.first;
      wchar_t nm[64];
      swprintf_s(nm, L"面板 %dx%d", c.cols, c.rows);
      Check(nm, r.ok && (int)r.panelDip.W() == expW && (int)r.panelDip.H() == exp.second,
            L"实测=" + std::to_wstring((int)r.panelDip.W()) + L"x" + std::to_wstring((int)r.panelDip.H()) +
                L" 期望=" + std::to_wstring(expW) + L"x" + std::to_wstring(exp.second));
      wchar_t nm2[64];
      swprintf_s(nm2, L"perPage %dx%d", c.cols, c.rows);
      Check(nm2, r.perPage == c.expPerPage, L"实测=" + std::to_wstring(r.perPage) +
                                                L" 期望=" + std::to_wstring(c.expPerPage));
    }
    // REV-22：显示行数只改变几何，不能改变翻页、拖放和命中的索引基准。
    struct CompactCase { int cols, rows, items, visibleRows; };
    for (const auto& c : {CompactCase{3,3,1,1}, {3,3,3,1}, {3,3,4,2},
                          {4,4,8,2}, {5,4,9,2}, {5,4,15,3}, {5,4,16,4}}) {
      LayoutInput in;
      in.grid = {c.cols, c.rows};
      in.itemCount = c.items;
      in.currentPage = 1;  // 删除条目后从原末页回到唯一的一页
      in.anchor = anchorCenter;
      in.workArea = work;
      in.dpi = dpi96;
      in.graphicPx = 48;
      const auto r = LayoutEngine::Compute(in);
      const auto expected = expPanelDip(c.cols, c.visibleRows);
      const auto& last = r.cells[c.items - 1];
      const POINT center{(last.left + last.right) / 2, (last.top + last.bottom) / 2};
      const int expectedRows = injectBreak && c.items == 9 ? c.rows : c.visibleRows;
      Check((L"REV-22 单页收行 " + std::to_wstring(c.cols) + L"列 " + std::to_wstring(c.items) + L"项").c_str(),
            r.ok && r.page == 0 && r.pageCount == 1 && r.perPage == c.cols * c.rows &&
            r.gridUsed.cols == c.cols && r.gridUsed.rows == expectedRows &&
            r.panelDip.W() == expected.first && r.panelDip.H() == expected.second &&
            r.cellCount == c.items && last.bottom <= r.panel.bottom &&
            LayoutEngine::CellIndexAtPoint(r, center, r.perPage) == c.items - 1,
            L"行数=" + std::to_wstring(r.gridUsed.rows) + L" 期望=" + std::to_wstring(expectedRows));
    }
  }
  {
    // 空态（2×1 格）—— 现行契约：与有内容态**同一套** M 与 S（D33 明确"否则会有两套格距"）
    LayoutInput in;
    in.grid = GridSpec{3, 3};
    in.itemCount = 0;
    in.anchor = anchorCenter;
    in.workArea = work;
    in.dpi = dpi96;
    in.graphicPx = 48;
    LayoutResult r = LayoutEngine::Compute(in);
    const int S = LayoutEngine::kTileStepDip;
    const int contentH = LayoutEngine::kIconDip + LayoutEngine::kContentNameGapDip +
                         LayoutEngine::kContentNameLineDip;
    int ref = (contentH < S) ? contentH : S;
    int M = (S - ref + 1) / 2;
    if (M < LayoutEngine::kPadMinDip) M = LayoutEngine::kPadMinDip;
    const int ew = 2 * M + LayoutEngine::kEmptyCols * S;
    const int eh = 2 * M + LayoutEngine::kEmptyRows * S;
    Check(L"空态面板 = 2M + 2×S / 2M + 1×S（与有内容态同一套格距）",
          r.ok && r.empty && (int)r.panelDip.W() == ew && (int)r.panelDip.H() == eh,
          L"实测=" + std::to_wstring((int)r.panelDip.W()) + L"x" + std::to_wstring((int)r.panelDip.H()) +
              L" 期望=" + std::to_wstring(ew) + L"x" + std::to_wstring(eh));
    Check(L"空态 pageCount=0 且无圆点", r.pageCount == 0 && !r.dotsVisible && r.itemsOnPage == 0,
          L"pageCount=" + std::to_wstring(r.pageCount));
  }
  {
    // 包围盒（2026-10-15 · D29 · 居中放大）：面板以块中心为中心且远大于图标格
    //   ⇒ **展开包围盒 == 面板本身**。
    //   ⚠ 旧的两条公式 —— 向下 `max(面板宽,96) × (96+8+面板高)`、向右 `(96+8+面板宽) × max(96,面板高)`
    //     —— 属"朝某一侧展开"，已随方向概念整体作废（用户：「不是像某一侧展开」）。
    LayoutInput in;
    in.grid = GridSpec{3, 3};
    in.itemCount = 9;
    in.anchor = anchorCenter;
    in.workArea = work;
    in.dpi = dpi96;
    in.graphicPx = 48;
    LayoutResult d = LayoutEngine::Compute(in);
    Check(L"居中放大包围盒 == 面板（不含 96+8 的偏移带）",
          (int)d.widgetDip.W() == (int)d.panelDip.W() && (int)d.widgetDip.H() == (int)d.panelDip.H(),
          L"实测=" + std::to_wstring((int)d.widgetDip.W()) + L"x" + std::to_wstring((int)d.widgetDip.H()) +
              L" 面板=" + std::to_wstring((int)d.panelDip.W()) + L"x" + std::to_wstring((int)d.panelDip.H()));
    Check(L"居中放大：包围盒 == 面板矩形（逐值）",
          d.widget.left == d.panel.left && d.widget.top == d.panel.top &&
              d.widget.right == d.panel.right && d.widget.bottom == d.panel.bottom,
          L"widget=" + RectStr(d.widget) + L" panel=" + RectStr(d.panel));
    // 换网格也必须遵守同一条：包围盒 == 面板
    {
      LayoutInput in4;
      in4.grid = GridSpec{5, 4};
      in4.itemCount = 20;
      in4.anchor = anchorCenter;
      in4.workArea = work;
      in4.dpi = dpi96;
      LayoutResult d4 = LayoutEngine::Compute(in4);
      Check(L"居中放大：5x4 网格同样 包围盒 == 面板",
            d4.widget.left == d4.panel.left && d4.widget.top == d4.panel.top &&
                d4.widget.right == d4.panel.right && d4.widget.bottom == d4.panel.bottom,
            L"widget=" + RectStr(d4.widget) + L" panel=" + RectStr(d4.panel));
    }
  }

  // ================= ② 分页（验收 3 的后半） =================
  Row(L"\n## ② 分页模型");
  {
    LayoutInput in;
    in.grid = GridSpec{5, 4};
    in.itemCount = 21;
    in.anchor = anchorCenter;
    in.workArea = work;
    in.dpi = dpi96;
    LayoutResult r = LayoutEngine::Compute(in);
    Check(L"21 项 @5x4 → pageCount=2", r.pageCount == 2, L"实测=" + std::to_wstring(r.pageCount));
    Check(L"第 2 页 itemsOnPage=1", (r.page == 0) && (r.itemsOnPage == 20), L"page0 items=" + std::to_wstring(r.itemsOnPage));
    in.currentPage = 1;
    LayoutResult r2 = LayoutEngine::Compute(in);
    Check(L"REV-22 末页仅一项也保留完整分页几何与离场格位",
          r.gridUsed.rows == 4 && r2.gridUsed.rows == 4 && r2.perPage == 20 &&
          EqualRect(&r.panel, &r2.panel) && EqualRect(&r.cells[19], &r2.cells[19]) &&
          !IsRectEmpty(&r2.cells[19]) && r2.cellCount == 1, L"5×4，21 项");
    Check(L"翻到第 2 页 itemsOnPage=1", r2.page == 1 && r2.itemsOnPage == 1,
          L"page=" + std::to_wstring(r2.page) + L" items=" + std::to_wstring(r2.itemsOnPage));
    in.currentPage = 99;   // 越界页 → 必须收窄，不越界访问
    LayoutResult r3 = LayoutEngine::Compute(in);
    Check(L"越界 currentPage 收窄到末页", r3.page == 1, L"实测 page=" + std::to_wstring(r3.page));
    Check(L"圆点出现且数量=页数", r3.dotsVisible && r3.dotCount == 2, L"dots=" + std::to_wstring(r3.dotCount));
    bool fits = true;
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
      auto sample = in;
      sample.dpi = dpi;
      const auto layout = LayoutEngine::Compute(sample);
      fits &= layout.dotCount == 2 && layout.dotRadiusDip > 0 &&
              layout.dotRadiusDip * dpi / 96.0 * LayoutEngine::kActiveDotScale * 2.0 + 1.0
                  <= layout.cellMarginYPx + 1e-6;
    }
    Check(L"活动分页圆点在四档 DPI 均留出抗锯齿边距", fits, L"");
    // 格子几何（D33/D36 现行契约：第 1 格落在 面板左上 + M；节距 == S）
    in.currentPage = 0;
    in.grid = GridSpec{3, 3};
    in.itemCount = 9;
    LayoutResult r4 = LayoutEngine::Compute(in);
    const int M4 = r4.cellMarginPx;
    const int S4 = (r4.cellCount > 0) ? (r4.cells[1].left - r4.cells[0].left) : 0;
    bool cellOk = (r4.cellCount == 9) && (r4.cells[0].left == r4.panel.left + M4) &&
                  (r4.cells[0].top == r4.panel.top + M4) &&
                  (r4.cells[1].left == r4.cells[0].left + S4) &&
                  (r4.cells[1].top == r4.cells[0].top) &&
                  (r4.cells[3].top == r4.cells[0].top + S4);
    Check(L"首格在面板内 +(M,M)、节距 == S（D33/D36 现行口径）", cellOk,
          L"cell0=" + RectStr(r4.cells[0]) + L" cell1=" + RectStr(r4.cells[1]) + L" M=" +
              std::to_wstring(M4) + L" S=" + std::to_wstring(S4));
    Check(L"子项数=9 时每页 9 项", r4.cellCount == 9, L"cells=" + std::to_wstring(r4.cellCount));
  }

  // ================= ③ DPI（验收 4） =================
  Row(L"\n## ③ DPI 缩放（物理像素 = round(DIP × dpi/96)）");
  // ⚠ 2026-10-16（D36 轮）修正陈旧期望：原表硬写 D32 之前的 324/336、405/420…
  //   D33 之后面板 = 2M + n×S（S 与 M 都由 DIP 常量按 dpi 换算），这里按现行契约现算，
  //   仍在夹具内独立手算（不调被测函数），保持可反证性。
  struct DpiCase { UINT dpi; int expW, expH; };
  {
    std::vector<DpiCase> tmp;
    const UINT dpiList[] = {96, 120, 144, 192};
    for (UINT d : dpiList) {
      const int S = LayoutEngine::ScaleDip(LayoutEngine::kTileStepDip, d);
      const int gpx = LayoutEngine::ScaleDip(LayoutEngine::kIconDip, d);
      const int cH = gpx + LayoutEngine::ScaleDip(LayoutEngine::kContentNameGapDip, d) +
                     LayoutEngine::ScaleDip(LayoutEngine::kContentNameLineDip, d);
      int ref = (cH < S) ? cH : S;
      int m = (S - ref + 1) / 2;
      const int mn = LayoutEngine::ScaleDip(LayoutEngine::kPadMinDip, d);
      if (m < mn) m = mn;
      tmp.push_back(DpiCase{d, 2 * m + 3 * S, 2 * m + 3 * S});
    }
    for (const auto& d : tmp) {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.anchor = MakeRect(400, 300, (int)(96 * d.dpi / 96), (int)(96 * d.dpi / 96));
      in.workArea = MakeRect(0, 0, (int)(1920 * d.dpi / 96), (int)(1040 * d.dpi / 96));
      in.dpi = d.dpi;
      in.graphicPx = LayoutEngine::ScaleDip(LayoutEngine::kIconDip, d.dpi);
      LayoutResult r = LayoutEngine::Compute(in);
      wchar_t nm[64];
      swprintf_s(nm, L"面板物理尺寸 == 2M + 3S（含 M 依据 = 内容块高）@%u dpi", d.dpi);
      Check(nm, r.ok && (r.panel.right - r.panel.left) == d.expW &&
                    (r.panel.bottom - r.panel.top) == d.expH,
            L"实测=" + std::to_wstring(r.panel.right - r.panel.left) + L"x" +
                std::to_wstring(r.panel.bottom - r.panel.top) + L" 期望=" + std::to_wstring(d.expW) +
                L"x" + std::to_wstring(d.expH));
      const int S = LayoutEngine::ScaleDip(LayoutEngine::kTileStepDip, d.dpi);
      Check(L"格子物理边长 == S（排版量按 dpi 换算）",
            (r.cells[0].right - r.cells[0].left) == S,
            L"实测=" + std::to_wstring(r.cells[0].right - r.cells[0].left) + L" 期望=" +
                std::to_wstring(S) + L" @dpi=" + std::to_wstring(d.dpi));
    }
  }

  // ================= ③b D32：面板格距 = **方形**格边长（由桌面网格步长取 min 得来）=================
  //  用户口径两段（同一天）：
  //    · 先：「展开后 9 个条目**各占一格真实桌面网格**」（方案 A）
  //    · 再：「**让大框和小框一样是正方形的**」（大框 = 展开的面板，小框 = 收起态的块；圆角照旧）
  //  ⇒ 契约 = 面板内部的**格边长 S 与四边留白 M 两轴同值**，面板是 `2M + n·S` 的**正方形**。
  //  ⚠ 桌面格步 `95×128` **本身不是方形**（纵向那 33px 是名称行的空间）⇒ 必须二选一，取**小者**：
  //    取 min 时横向仍逐像素对齐桌面列；取 max 则横向比桌面列宽（3 列 384px > 桌面 3 格 285px）。
  //    本节专门造一条"注入非方形格步 ⇒ 输出必须方形"的用例（**忘了取 min 就会红**）。
  //  判据分四层，**每层都要能反证**（破坏任一层必须报红）：
  //    ① 尺寸：面板 = 2M + n·S，且**宽 == 高**（大框方）
  //    ② 节距：相邻格子间距 **逐像素 == S**，且横向间距 == 纵向间距（格子方）
  //    ③ 留白：左右留白 == 上下留白 == M（"上下和左右距离相等"）
  //    ④ 回退：不给格步时**逐值等于**旧契约 324×336（既有断言与失败路径不变）
  Row(L"\n## ③b 面板格距 = 排版量 S（D33 起**不再跟桌面格步走**；D36 起 M 依据 = 内容块高）");
  // ⚠⚠ 2026-10-16（D36 轮）**如实说明本段被整体改写的原因**：
  //   本段原先是 D32 的判据（"面板格距 == 桌面格步取 min、注入 95×128 ⇒ S=95、M=20"）。
  //   D33（用户 2026-10-16「不要内部文件大小与桌面网格对齐了，只要求图标大小一致」）
  //   **明确把 `in.tileStepX/Y` 从产品路径上摘掉了**（LayoutEngine.cpp 里已注明"不再读"），
  //   于是本段 21 条断言在 D33 落地后就一直报红 —— 属"断言没跟着契约改"，不是被测代码坏。
  //   ⇒ 按**现行契约**重写：S = kTileStepDip（唯一的排版自由度），
  //     注入的桌面格步必须**被忽略**（这本身就是 D33 的可断言语义，下面保留该负向用例）。
  {
    const UINT dpi = 120;
    const int g = 60;
    // 现行契约（独立算式，不调被测函数）：
    const int S = LayoutEngine::ScaleDip(LayoutEngine::kTileStepDip, dpi);          // 85
    const int contentH = g + LayoutEngine::ScaleDip(LayoutEngine::kContentNameGapDip, dpi) +
                         LayoutEngine::ScaleDip(LayoutEngine::kContentNameLineDip, dpi);   // 60+5+18 = 83
    int refH = (contentH < S) ? contentH : S;
    int expM = (S - refH + 1) / 2;
    const int minPadPx = LayoutEngine::ScaleDip(LayoutEngine::kPadMinDip, dpi);
    if (expM < minPadPx) expM = minPadPx;                                            // 8 DIP = 10px
    const int expW = 2 * expM + 3 * S;                                               // 275
    const int expH = expW;                                                           // 方形

    // ① 注入**非方形**桌面格步 ⇒ 必须被忽略，输出仍是"排版量 S"的方形面板
    {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.dpi = dpi;
      in.workArea = MakeRect(0, 0, 2400, 1500);
      in.graphicPx = g;
      in.tileStepX = 95;
      in.tileStepY = 128;
      in.anchor = MakeRect(1000, 600, 85, 85);
      LayoutResult r = LayoutEngine::Compute(in);
      Check(L"D33 注入桌面格步被忽略 ⇒ 面板 = 2M + 3S 且**宽==高**（大框方形）",
            r.ok && (r.panel.right - r.panel.left) == expW && (r.panel.bottom - r.panel.top) == expH,
            L"实测=" + std::to_wstring(r.panel.right - r.panel.left) + L"x" +
                std::to_wstring(r.panel.bottom - r.panel.top) + L" 期望=" + std::to_wstring(expW) + L"x" +
                std::to_wstring(expH) + L"（S=" + std::to_wstring(S) + L" M=" +
                std::to_wstring(r.cellMarginPx) + L"）");
      Check(L"D36 四边留白同值：Mx == My == max(kPadMinDip,⌈(S−内容块高)/2⌉)（用户「上下和左右距离相等」）",
            r.cellMarginPx == expM && r.cellMarginYPx == expM,
            L"Mx=" + std::to_wstring(r.cellMarginPx) + L" My=" + std::to_wstring(r.cellMarginYPx) +
                L" 期望=" + std::to_wstring(expM));
      // ② 节距 == S（两轴同值）
      const int pitchX = (int)(r.cells[1].left - r.cells[0].left);
      const int pitchY = (int)(r.cells[3].top - r.cells[0].top);
      Check(L"横向节距 == 排版量 S", pitchX == S,
            L"pitchX=" + std::to_wstring(pitchX) + L" S=" + std::to_wstring(S));
      Check(L"纵向节距 == 排版量 S（**不是**注入的 128 —— 还在读桌面格步就红）",
            pitchY == S,
            L"pitchY=" + std::to_wstring(pitchY) + L" S=" + std::to_wstring(S) +
                L"（注入的纵向桌面格步是 128，按 D33 必须被忽略）");
      Check(L"格子是正方形（格宽 == 格高 == S）",
            (r.cells[0].right - r.cells[0].left) == (r.cells[0].bottom - r.cells[0].top) &&
                (r.cells[0].right - r.cells[0].left) == S,
            L"cell0=" + RectStr(r.cells[0]));
      // ③ 留白相等（左右、上下、且两轴同值）
      const int leftGap = (int)(r.cells[0].left - r.panel.left);
      const int rightGap = (int)(r.panel.right - r.cells[2].right);
      const int topGap = (int)(r.cells[0].top - r.panel.top);
      const int botGap = (int)(r.panel.bottom - r.cells[6].bottom);
      Check(L"格子带在面板内居中（左右留白相等）", leftGap == rightGap,
            L"左=" + std::to_wstring(leftGap) + L" 右=" + std::to_wstring(rightGap));
      Check(L"格子带在面板内居中（上下留白相等）", topGap == botGap,
            L"上=" + std::to_wstring(topGap) + L" 下=" + std::to_wstring(botGap));
      Check(L"四边留白两轴相等（上下 == 左右）", leftGap == topGap && leftGap == expM,
            L"左=" + std::to_wstring(leftGap) + L" 上=" + std::to_wstring(topGap) +
                L" 期望=" + std::to_wstring(expM));
      // ④ D36 主判据（内容包络上下留白相等）放在 --test-widget 里断言 ——
      //    那里已包含 Renderer.h；本文件的渲染器无关（纯布局），不重复引入依赖。
    }
    // ①' 只给一个轴也必须得到同一结果（D33：两轴都不再被读取）
    {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.dpi = dpi;
      in.workArea = MakeRect(0, 0, 2400, 1500);
      in.graphicPx = 60;
      in.tileStepX = 95;
      in.anchor = MakeRect(1000, 600, 85, 85);
      LayoutResult r = LayoutEngine::Compute(in);
      Check(L"只给横向格步 ⇒ 仍与两轴都给时逐值相同（不被读取）",
            (r.cells[3].top - r.cells[0].top) == S && (r.cells[1].left - r.cells[0].left) == S,
            L"pitchY=" + std::to_wstring(r.cells[3].top - r.cells[0].top) + L" pitchX=" +
                std::to_wstring(r.cells[1].left - r.cells[0].left) + L" S=" + std::to_wstring(S));
    }
    // ③' 不提供格步 ⇒ **与提供时逐值相同**（D33 之后不存在"回退旧契约"这条路径了；
    //     保留本用例是为了钉死"少传一个字段不会悄悄换一套几何"）
    {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.dpi = 96;
      in.workArea = MakeRect(0, 0, 1920, 1040);
      in.anchor = MakeRect(800, 400, 96, 96);
      in.graphicPx = 48;
      LayoutResult r = LayoutEngine::Compute(in);
      const int S96 = LayoutEngine::kTileStepDip;
      const int cH96 = 48 + LayoutEngine::kContentNameGapDip + LayoutEngine::kContentNameLineDip;
      int ref96 = (cH96 < S96) ? cH96 : S96;
      int m96 = (S96 - ref96 + 1) / 2;
      if (m96 < LayoutEngine::kPadMinDip) m96 = LayoutEngine::kPadMinDip;
      Check(L"未给格步 ⇒ 面板仍 = 2M + 3S（与给了格步同一条路径，无隐藏回退）",
            (r.panel.right - r.panel.left) == 2 * m96 + 3 * S96 &&
                (r.panel.bottom - r.panel.top) == 2 * m96 + 3 * S96,
            L"实测=" + std::to_wstring(r.panel.right - r.panel.left) + L"x" +
                std::to_wstring(r.panel.bottom - r.panel.top) + L" 期望=" +
                std::to_wstring(2 * m96 + 3 * S96));
      Check(L"未给格步 ⇒ 格子节距 == S（不是旧的 92+8）",
            (r.cells[1].left - r.cells[0].left) == S96 && (r.cells[3].top - r.cells[0].top) == S96,
            L"pitch=" + std::to_wstring(r.cells[1].left - r.cells[0].left) + L"x" +
                std::to_wstring(r.cells[3].top - r.cells[0].top) + L" S=" + std::to_wstring(S96));
      Check(L"未给格步 ⇒ 格子边长 == S（不是旧的 92）", (r.cells[0].right - r.cells[0].left) == S96,
            L"cell0=" + RectStr(r.cells[0]));
    }
    // ④ 负向：格步**非法**（0/负）时不得当成"很小的格" —— 结果必须与不传时逐值相同
    {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.dpi = 96;
      in.workArea = MakeRect(0, 0, 1920, 1040);
      in.anchor = MakeRect(800, 400, 96, 96);
      in.graphicPx = 48;
      in.tileStepX = -5;   // 非法
      in.tileStepY = 0;    // 非法
      LayoutResult r = LayoutEngine::Compute(in);
      const int S96 = LayoutEngine::kTileStepDip;
      const int cH96 = 48 + LayoutEngine::kContentNameGapDip + LayoutEngine::kContentNameLineDip;
      int ref96 = (cH96 < S96) ? cH96 : S96;
      int m96 = (S96 - ref96 + 1) / 2;
      if (m96 < LayoutEngine::kPadMinDip) m96 = LayoutEngine::kPadMinDip;
      Check(L"非法格步 ⇒ 与不传时逐值相同（不是把负格距当输入）",
            (r.panel.right - r.panel.left) == 2 * m96 + 3 * S96 &&
                (r.panel.bottom - r.panel.top) == 2 * m96 + 3 * S96,
            L"实测=" + std::to_wstring(r.panel.right - r.panel.left) + L"x" +
                std::to_wstring(r.panel.bottom - r.panel.top) + L" 期望=" +
                std::to_wstring(2 * m96 + 3 * S96));
    }
  }

  // ================= ④ 居中放大：面板以"块"中心为中心（D29） =================
  // 用户口径（2026-10-15）：「像手机打开软件那样自然的放大过渡，而不是像某一侧展开」
  //   ⇒ 面板**以块的中心为中心**四边对称张开；方向/翻转/避让概念整体作废。
  // 本节的判据全部围绕"对称"这一条，且**两端可反证**（破坏居中后必须报红）。
  Row(L"\n## ④ 居中放大（面板中心 == 块中心；贴边才 clamp）");
  {
    const int dpi = dpi96;
    // ⚠ D56（KI-176）：原名 `work`，与外层同名（C4456 遮蔽）⇒ 改名 `work4`。
    const RECT work4 = MakeRect(0, 0, 1920, 1040);
    // ① 空间充足（锚点在正中）⇒ 面板中心必须**逐值等于**块中心
    {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.dpi = dpi;
      in.workArea = work4;
      in.graphicPx = 48;
      in.label = L"文件夹";
      in.anchor = MakeRect(800, 400, 96, 96);
      LayoutResult r = LayoutEngine::Compute(in);
      const double bcx = (r.collapsedIconRect.left + r.collapsedIconRect.right) / 2.0;
      const double bcy = (r.collapsedIconRect.top + r.collapsedIconRect.bottom) / 2.0;
      const double pcx = (r.panel.left + r.panel.right) / 2.0;
      const double pcy = (r.panel.top + r.panel.bottom) / 2.0;
      Check(L"居中放大：面板中心 == 块中心（X，±1px）", std::abs(pcx - bcx) <= 1.0,
            L"块中心x=" + std::to_wstring((int)bcx) + L" 面板中心x=" + std::to_wstring((int)pcx));
      Check(L"居中放大：面板中心 == 块中心（Y，±1px）", std::abs(pcy - bcy) <= 1.0,
            L"块中心y=" + std::to_wstring((int)bcy) + L" 面板中心y=" + std::to_wstring((int)pcy));
      Check(L"居中放大：未触边 ⇒ 无 clamp 标记",
            !r.clampedL && !r.clampedT && !r.clampedR && !r.clampedB,
            L"clamp(LTRB)=" + std::wstring(r.clampedL ? L"1" : L"0") +
                (r.clampedT ? L"1" : L"0") + (r.clampedR ? L"1" : L"0") + (r.clampedB ? L"1" : L"0"));
      Check(L"居中放大：面板完整可见", r.fullyVisible, L"panel=" + RectStr(r.panel));
      // 对称性：四边到块中心等距（左右等距、上下等距）
      Check(L"居中放大：左右留白相等（对称）",
            std::abs((bcx - r.panel.left) - (r.panel.right - bcx)) <= 1.0,
            L"左=" + std::to_wstring((int)(bcx - r.panel.left)) + L" 右=" +
                std::to_wstring((int)(r.panel.right - bcx)));
      Check(L"居中放大：上下留白相等（对称）",
            std::abs((bcy - r.panel.top) - (r.panel.bottom - bcy)) <= 1.0,
            L"上=" + std::to_wstring((int)(bcy - r.panel.top)) + L" 下=" +
                std::to_wstring((int)(r.panel.bottom - bcy)));
    }
    // ② 贴四角 ⇒ 必然 clamp，且**仍完整可见**（B′：用户已确认接受角落退化）
    {
      const wchar_t* nm[] = {L"左上角", L"右上角", L"左下角", L"右下角"};
      const int ax[] = {0, work4.right - 96, 0, work4.right - 96};
      const int ay[] = {0, 0, work4.bottom - 96, work4.bottom - 96};
      int bad = 0, noClamp = 0;
      for (int i = 0; i < 4; ++i) {
        LayoutInput in;
        in.grid = GridSpec{3, 3};
        in.itemCount = 9;
        in.dpi = dpi;
        in.workArea = work4;
        in.graphicPx = 48;
        in.label = L"文件夹";
        in.anchor = MakeRect(ax[i], ay[i], 96, 96);
        LayoutResult r = LayoutEngine::Compute(in);
        if (!r.fullyVisible) ++bad;
        const bool anyClamp = r.clampedL || r.clampedT || r.clampedR || r.clampedB;
        if (!anyClamp) ++noClamp;
        Check((std::wstring(L"贴") + nm[i] + L"：面板仍完整可见（clamp 生效）").c_str(), r.fullyVisible,
              L"panel=" + RectStr(r.panel) + L" work=" + RectStr(work4));
      }
      Check(L"贴四角：全部完整可见", bad == 0, L"越界=" + std::to_wstring(bad));
      Check(L"贴四角：都触发了 clamp（居中必然被边界推开）", noClamp == 0,
            L"未 clamp 的用例=" + std::to_wstring(noClamp));
    }
    // ③ 居中放大的包围盒：面板远大于图标格 ⇒ widget == panel
    {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.dpi = dpi;
      in.workArea = work4;
      in.graphicPx = 48;
      in.anchor = MakeRect(800, 400, 96, 96);
      LayoutResult r = LayoutEngine::Compute(in);
      Check(L"居中放大：展开包围盒 == 面板（面板含住图标格）",
            r.widget.left == r.panel.left && r.widget.top == r.panel.top &&
                r.widget.right == r.panel.right && r.widget.bottom == r.panel.bottom,
            L"widget=" + RectStr(r.widget) + L" panel=" + RectStr(r.panel));
    }
  }

  // ================= ⑥ 真机工作区与任务栏（规则②） =================
  Row(L"\n## ⑥ 真机显示器与工作区（任务栏扣减的证据）");
  {
    std::vector<MonitorInfoLite> mon = EnumMonitors();
    Row(L"    显示器数量=" + std::to_wstring(mon.size()));
    for (size_t i = 0; i < mon.size(); ++i) {
      Row(L"    #" + std::to_wstring(i) + (mon[i].primary ? L"(主)" : L"") +
          L" full=" + RectStr(mon[i].full) + L" work=" + RectStr(mon[i].work) +
          L" 扣减(左/上/右/下)=" + std::to_wstring(mon[i].work.left - mon[i].full.left) + L"/" +
          std::to_wstring(mon[i].work.top - mon[i].full.top) + L"/" +
          std::to_wstring(mon[i].full.right - mon[i].work.right) + L"/" +
          std::to_wstring(mon[i].full.bottom - mon[i].work.bottom));
    }
    Check(L"至少 1 个显示器", !mon.empty(), L"count=" + std::to_wstring(mon.size()));
    if (mon.size() < 2) {
      Row(L"    ⚠ 多屏边界（规则⑤）：本机仅 1 个显示器 → **未测**（不得写通过）");
    } else {
      // 多屏：按"面板所属显示器"的工作区 clamp，不跨屏
      for (size_t i = 0; i < mon.size(); ++i) {
        LayoutInput in;
        in.grid = GridSpec{3, 3};
        in.itemCount = 9;
        in.workArea = mon[i].work;
        in.dpi = dpi96;
        in.anchor = MakeRect(mon[i].work.left + 8, mon[i].work.bottom - 96, 96, 96);  // 贴该屏底部
        LayoutResult r = LayoutEngine::Compute(in);
        Check((L"多屏 #" + std::to_wstring(i) + L" 贴底不越界").c_str(), r.fullyVisible,
              L"panel=" + RectStr(r.panel) + L" work=" + RectStr(mon[i].work));
      }
    }
    // 用真机工作区再跑一遍"贴四边"
    if (!mon.empty()) {
      const RECT w = mon[0].work;
      int bad = 0;
      const int xs[] = {w.left, w.right - 96, (w.left + w.right) / 2};
      const int ys[] = {w.top, w.bottom - 96, (w.top + w.bottom) / 2};
      for (int xi = 0; xi < 3; ++xi) {
        for (int yi = 0; yi < 3; ++yi) {
            LayoutInput in;
            in.grid = GridSpec{5, 4};
            in.itemCount = 20;
            in.workArea = w;
            in.dpi = dpi96;
            in.anchor = MakeRect(xs[xi], ys[yi], 96, 96);
            LayoutResult r = LayoutEngine::Compute(in);
            if (!r.fullyVisible) ++bad;
          }
        }
      Check(L"真机工作区 3x3 锚点（居中放大）：全部完整可见", bad == 0, L"越界=" + std::to_wstring(bad));
    }
  }

  // ================= ⑦ B4i · 桌面网格吸附（验收 A25） =================
  // 为什么要断言在"纯函数"上：吸附数学不碰窗口/不查桌面 ⇒ 可以被逐条判定，
  //   而"松手时真的调了它"由 --test-widget 的真窗口断言负责（分工与 LayoutEngine 既有风格一致）。
  // 破坏模式（injectBreak）：把 SnapAnchorToGrid 换成**恒等函数**（等价于"没实现吸附"）
  //   —— 本节的断言必须报红，否则这一节就是"永远绿的夹具"（门禁 0 要求两端可反证）。
  Row(L"\n## ⑦ B4i 桌面网格吸附（纯函数判定表；破坏模式 = 吸附变恒等）");
  {
    // 合成环境：与真机无关，保证逐字可复现（本机真机步长 95×128 只作对照，不进判定）
    const RECT w2 = MakeRect(0, 0, 1920, 1040);
    const int iconPx = 120;                  // 96 DIP @125%
    const int stepX = 95, stepY = 128;       // 与 B4i §2.1 实测一致

    struct SnapCase {
      const wchar_t* name;
      POINT in;
      POINT want;
    };
    // 每条都手算过：origin = 工作区左上 (0,0)
    const SnapCase cases[] = {
        // 恰好落在格点上 → 不动
        {L"已在格点 (0,0)",           POINT{0, 0},           POINT{0, 0}},
        {L"已在格点 (190,256)",       POINT{190, 256},       POINT{190, 256}},
        // 最近格点（四舍五入，不是向下取整）
        {L"(40,60) → 最近格点 (0,0)", POINT{40, 60},        POINT{0, 0}},
        {L"(60,70) → 最近格点 (95,128)", POINT{60, 70},     POINT{95, 128}},
        {L"(140,180) → (95,128)",     POINT{140, 180},      POINT{95, 128}},
        {L"(150,200) → (190,256)",    POINT{150, 200},      POINT{190, 256}},
        // 负值（拖到工作区左/上之外）→ 夹到 0 索引
        {L"(-500,-500) → (0,0)",      POINT{-500, -500},    POINT{0, 0}},
        // 远超右下 → 夹到"仍能完整可见"的最大格点
        //   maxKx = (1920-120-0)/95 = 18 ⇒ x = 18*95 = 1710（1710+120 = 1830 ≤ 1920 ✓）
        //   maxKy = (1040-120-0)/128 = 7 ⇒ y = 7*128 = 896（896+120 = 1016 ≤ 1040 ✓）
        {L"(9999,9999) → 最大合法格点", POINT{9999, 9999},  POINT{1710, 896}},
    };
    for (const auto& c : cases) {
      POINT got = injectBreak ? c.in
                              : LayoutEngine::SnapAnchorToGrid(c.in, iconPx, w2, stepX, stepY);
      const bool ok = (got.x == c.want.x && got.y == c.want.y);
      Check(c.name, ok, L"实测=(" + std::to_wstring(got.x) + L"," + std::to_wstring(got.y) +
                            L") 期望=(" + std::to_wstring(c.want.x) + L"," +
                            std::to_wstring(c.want.y) + L")");
    }

    // 规则③：step <= 0 → 原样返回（调用方已回退常量，不该在这里再猜）
    {
      const POINT got = LayoutEngine::SnapAnchorToGrid(POINT{137, 291}, iconPx, w2, 0, 0);
      const bool ok = (got.x == 137 && got.y == 291);
      Check(L"step=0 → 原样返回（不做任何吸附）", injectBreak ? false : ok,
            L"实测=(" + std::to_wstring(got.x) + L"," + std::to_wstring(got.y) + L")");
    }
    // 规则③：工作区比图标还小 → 返回工作区左上角（"尽量可见"的最后手段）
    {
      const RECT tiny = MakeRect(100, 200, 80, 80);   // 80 < iconPx 120
      const POINT got = LayoutEngine::SnapAnchorToGrid(POINT{500, 500}, iconPx, tiny, stepX, stepY);
      const bool ok = (got.x == 100 && got.y == 200);
      Check(L"工作区 < 图标 → 返回工作区左上角", injectBreak ? false : ok,
            L"实测=(" + std::to_wstring(got.x) + L"," + std::to_wstring(got.y) + L")");
    }

    // 双性质枚举（B4i-计划 §S5 要求）：吸附后**必须**同时满足
    //   ① 落在格点上（误差 0 px）；② 图标完整可见（不越工作区）。
    //   用 30 组确定性伪随机点（固定种子，不用 rand() ⇒ 逐字可复现）。
    {
      int offGrid = 0, outOfWork = 0, n = 0;
      unsigned int seed = 0x9E3779B9u;   // 固定种子
      for (int i = 0; i < 30; ++i) {
        seed = seed * 1664525u + 1013904223u;   // LCG（确定性，跨机器一致）
        const int rx = (int)(seed % 2400u) - 300;      // -300 .. 2099
        seed = seed * 1664525u + 1013904223u;
        const int ry = (int)(seed % 1400u) - 200;      // -200 .. 1199
        const POINT p = injectBreak ? POINT{rx, ry}
                                    : LayoutEngine::SnapAnchorToGrid(POINT{rx, ry}, iconPx, w2,
                                                                     stepX, stepY);
        ++n;
        // ① 格点：x ≡ 0 (mod stepX) 且 y ≡ 0 (mod stepY)（origin=(0,0)）
        if ((p.x % stepX) != 0 || (p.y % stepY) != 0) ++offGrid;
        // ② 完整可见
        if (p.x < w2.left || p.y < w2.top || p.x + iconPx > w2.right || p.y + iconPx > w2.bottom)
          ++outOfWork;
      }
      Check(L"枚举 30 组：吸附结果全部落在格点上（误差 0px）", offGrid == 0,
            L"偏离格点=" + std::to_wstring(offGrid) + L"/" + std::to_wstring(n));
      Check(L"枚举 30 组：吸附后图标全部完整可见", outOfWork == 0,
            L"越界=" + std::to_wstring(outOfWork) + L"/" + std::to_wstring(n));
    }

    // 横向/纵向步长**不等**时必须分别吸附（本机真机就是 95×128 —— 用等步长的实现会错）
    {
      const POINT got = injectBreak ? POINT{100, 100}
                                    : LayoutEngine::SnapAnchorToGrid(POINT{100, 100}, iconPx, w2,
                                                                     stepX, stepY);
      // x: 100/95 = 1.05 → 最近 1 ⇒ 95 ; y: 100/128 = 0.78 → 最近 1 ⇒ 128
      const bool ok = (got.x == 95 && got.y == 128);
      Check(L"步长不等 (95x128) 时横纵分别吸附（不是同一个值）", ok,
            L"实测=(" + std::to_wstring(got.x) + L"," + std::to_wstring(got.y) + L") 期望=(95,128)");
    }
  }

  // ================= ⑦c KI-231①：屏幕点 → 格子号（纯几何） =================
  //   为什么要单独验：产品在**生长动画期**只能用这条纯函数解格子（`HitTestPart` 那会儿
  //   只认 Panel）。它算错 ⇒ 用户"提前点条目"会启动**另一个**条目，比"点了没反应"更糟。
  Row(L"\n## ⑦c KI-231①：CellIndexAtPoint（动画期点条目的几何）");
  {
    LayoutInput in;
    in.grid = GridSpec{3, 3};
    in.itemCount = 9;
    in.anchor = anchorCenter;
    in.workArea = work;
    in.dpi = dpi96;
    in.graphicPx = 48;
    const LayoutResult r = LayoutEngine::Compute(in);
    auto centerOf = [](const RECT& c) {
      return POINT{(c.left + c.right) / 2, (c.top + c.bottom) / 2};
    };
    // 破坏模式：整体偏 1（等价于"格子索引算错一位"），判定表必须因此报红
    const int bias = injectBreak ? 1 : 0;
    for (int i = 0; i < 9; ++i) {
      const POINT p = centerOf(r.cells[i]);
      const int got = LayoutEngine::CellIndexAtPoint(r, p, 9);
      Check((L"格心 → 格号 #" + std::to_wstring(i)).c_str(), got == i + bias,
            L"实测=" + std::to_wstring(got) + L" 期望=" + std::to_wstring(i + bias) +
                L" pt=(" + std::to_wstring(p.x) + L"," + std::to_wstring(p.y) + L")");
    }
    // 左缘外 1px（仍在面板内）⇒ 不是任何格子
    {
      const POINT p{r.cells[0].left - 1, (r.cells[0].top + r.cells[0].bottom) / 2};
      const int got = LayoutEngine::CellIndexAtPoint(r, p, 9);
      Check(L"格子左缘外 1px ⇒ -1（面板空白不算条目）", got == -1,
            L"实测=" + std::to_wstring(got));
    }
    // 第 9 格中心，但本页只有 5 项 ⇒ 空槽不算（不能启动一个不存在的条目）
    {
      const POINT p = centerOf(r.cells[8]);
      const int got = LayoutEngine::CellIndexAtPoint(r, p, 5);
      Check(L"itemCount=5 时第 9 格 ⇒ -1（空槽不算）", got == -1, L"实测=" + std::to_wstring(got));
    }
    // 屏幕外一点 ⇒ -1
    {
      const int got = LayoutEngine::CellIndexAtPoint(r, POINT{-99999, -99999}, 9);
      Check(L"屏幕外 ⇒ -1", got == -1, L"实测=" + std::to_wstring(got));
    }
  }

  // ================= ⑦b 自定义网格（2–8 列 × 1–6 行，上限 48 格） =================
  Row(L"\n## ⑦b 自定义网格与 48 格上限");
  {
    LayoutInput in48;
    in48.grid = GridSpec{8, 6};
    in48.itemCount = 48;
    in48.currentPage = 0;
    in48.anchor = RECT{600, 400, 696, 496};
    in48.workArea = RECT{0, 0, 1920, 1080};
    in48.dpi = 96;
    const LayoutResult r48 = LayoutEngine::Compute(in48);
    const POINT c47{(r48.cells[47].left + r48.cells[47].right) / 2,
                    (r48.cells[47].top + r48.cells[47].bottom) / 2};
    Check(L"自定义 8×6 单页 48 格完整布局且末格可命中",
          r48.ok && r48.perPage == 48 && r48.cellCount == 48 && r48.pageCount == 1 &&
              LayoutEngine::CellIndexAtPoint(r48, c47, 48) == 47,
          L"cells=" + std::to_wstring(r48.cellCount));

    in48.itemCount = 49;
    in48.currentPage = 1;
    const LayoutResult r49 = LayoutEngine::Compute(in48);
    Check(L"自定义 8×6 49 项分页为 2 页（末页 1 项）",
          r49.ok && r49.pageCount == 2 && r49.page == 1 && r49.itemsOnPage == 1,
          L"pages=" + std::to_wstring(r49.pageCount));

    GridSpec g{};
    const bool parseOk =
        TryParseGridText(L"2x1", &g) && g.cols == 2 && g.rows == 1 &&
        TryParseGridText(L"8X6", &g) && g.cols == 8 && g.rows == 6 &&
        NormalizeGridText(L"6X3", false) == L"6x3" &&
        !TryParseGridText(L"1x3", &g) && !TryParseGridText(L"9x3", &g) &&
        !TryParseGridText(L"4x7", &g) && !TryParseGridText(L"04x3", &g) &&
        NormalizeGridText(L"9x9", false) == L"3x3";
    Check(L"自定义网格解析/归一化（接受 2..8×1..6，拒绝越界与畸形）", parseOk, L"2..8x1..6");
  }

  // ================= ⑧ 负向自证（门禁 0） =================
  Row(L"\n## ⑧ 负向自证：断言函数必须能报红");
  {
    int savedBad = g_bad;
    int savedChecks = g_checks;
    // 故意用错误期望值调用同一个 Check()：必须使 g_bad 增加
    Check(L"[自证] 3x3 面板宽 = 999（故意错）", LayoutEngine::PanelWidthDip(3) == 999, L"负向用例");
    const bool caught = (g_bad == savedBad + 1);
    g_bad = savedBad;        // 回滚，避免污染真实结论
    g_checks = savedChecks;
    // 注意：这一条本身也要走 Check，故先算好布尔
    Check(L"负向自证：错误期望值确实被判红", caught, caught ? L"已报红" : L"未报红（夹具不可信！）");
  }

  // ================= 汇总与写盘 =================
  const int realBad = g_bad;
  Row(L"\n## 汇总");
  Row(L"checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(realBad));
  Row(std::wstring(L"结论: ") + (realBad == 0 ? L"pass" : L"fail"));

  if (!outDir.empty()) {
    CreateDirectoryW(outDir.c_str(), nullptr);
    std::wstring path = outDir + L"\\layout-report.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      std::string u8 = Narrow(g_table);
      DWORD wrote = 0;
      WriteFile(h, u8.data(), (DWORD)u8.size(), &wrote, nullptr);
      CloseHandle(h);
      Log::Info(L"test-layout 报告已写: " + path);
    } else {
      Log::Error(L"test-layout 报告写入失败: " + path);
    }
  } else {
    // 无目录参数时打到日志（stdout）
    for (const auto& line : [&] {
           std::vector<std::wstring> v;
           size_t p = 0;
           while (p <= g_table.size()) {
             size_t e = g_table.find(L'\n', p);
             if (e == std::wstring::npos) { v.push_back(g_table.substr(p)); break; }
             v.push_back(g_table.substr(p, e - p));
             p = e + 1;
           }
           return v;
         }()) {
      Log::Info(line);
    }
  }

  Log::Info(L"test-layout 完成 checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(realBad));
  return (realBad == 0) ? 0 : 2;
}

}  // namespace mf
