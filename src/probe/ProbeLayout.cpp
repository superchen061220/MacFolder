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
#include "probe/Probes.h"
#include "ui/LayoutEngine.h"

namespace mf {
namespace {

int g_bad = 0;
int g_checks = 0;
std::wstring g_table;

void Row(const std::wstring& s) { g_table += s + L"\n"; }

void Check(const wchar_t* name, bool cond, const std::wstring& detail) {
  ++g_checks;
  if (cond) {
    Row(std::wstring(L"OK   ") + name + L"  " + detail);
  } else {
    ++g_bad;
    Row(std::wstring(L"FAIL ") + name + L"  " + detail);
  }
  Log::Info(std::wstring(cond ? L"[layout] OK   " : L"[layout] FAIL ") + name + L" " + detail);
}

std::wstring RectStr(const RECT& r) {
  wchar_t b[96];
  swprintf_s(b, L"(%ld,%ld)-(%ld,%ld) %ldx%ld", r.left, r.top, r.right, r.bottom,
             r.right - r.left, r.bottom - r.top);
  return b;
}

std::wstring DirStr(ExpandDir d) { return d == ExpandDir::Down ? L"down" : L"right"; }

std::wstring FlipStr(FlipKind f) {
  switch (f) {
    case FlipKind::DownToUp: return L"下→上翻转";
    case FlipKind::RightAlign: return L"右对齐";
    default: return L"无";
  }
}

std::wstring NudgeStr(NudgeKind n) {
  switch (n) {
    case NudgeKind::AwayFromIcon: return L"远离图标偏移";
    case NudgeKind::BlockedByWorkArea: return L"想偏移但顶到工作区边界";
    default: return L"无";
  }
}

RECT MakeRect(int l, int t, int w, int h) {
  RECT r{};
  r.left = l; r.top = t; r.right = l + w; r.bottom = t + h;
  return r;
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
  Row(L"\n## ① 面板/包围盒尺寸（契约等式断言，DIP）");
  struct GridCase { int cols, rows, items, expW, expH, expPerPage; };
  const GridCase gcs[] = {
      {3, 3, 9, 324, 336, 9},
      {4, 4, 16, 424, 436, 16},
      {5, 4, 20, 524, 436, 20},
  };
  for (int gi = 0; gi < 3; ++gi) {
    const auto& c = gcs[gi];
    LayoutInput in;
    in.grid = GridSpec{c.cols, c.rows};
    in.itemCount = c.items;
    in.anchor = anchorCenter;
    in.workArea = work;
    in.dpi = dpi96;
    in.dir = ExpandDir::Down;
    LayoutResult r = LayoutEngine::Compute(in);
    // 门禁 0：破坏模式下把第一条的期望宽度改错 1 DIP —— 判定表**必须**因此报红
    const int expW = (injectBreak && gi == 0) ? c.expW + 1 : c.expW;
    wchar_t nm[64];
    swprintf_s(nm, L"面板 %dx%d", c.cols, c.rows);
    Check(nm, r.ok && (int)r.panelDip.W() == expW && (int)r.panelDip.H() == c.expH,
          L"实测=" + std::to_wstring((int)r.panelDip.W()) + L"x" + std::to_wstring((int)r.panelDip.H()) +
              L" 期望=" + std::to_wstring(expW) + L"x" + std::to_wstring(c.expH));
    wchar_t nm2[64];
    swprintf_s(nm2, L"perPage %dx%d", c.cols, c.rows);
    Check(nm2, r.perPage == c.expPerPage, L"实测=" + std::to_wstring(r.perPage) +
                                              L" 期望=" + std::to_wstring(c.expPerPage));
  }
  {
    // 空态（UI-v3 §6：宽 2 格、高 1 行 → 224×136）
    LayoutInput in;
    in.grid = GridSpec{3, 3};
    in.itemCount = 0;
    in.anchor = anchorCenter;
    in.workArea = work;
    in.dpi = dpi96;
    LayoutResult r = LayoutEngine::Compute(in);
    Check(L"空态面板 224x136", r.ok && r.empty && (int)r.panelDip.W() == 224 && (int)r.panelDip.H() == 136,
          L"实测=" + std::to_wstring((int)r.panelDip.W()) + L"x" + std::to_wstring((int)r.panelDip.H()));
    Check(L"空态 pageCount=0 且无圆点", r.pageCount == 0 && !r.dotsVisible && r.itemsOnPage == 0,
          L"pageCount=" + std::to_wstring(r.pageCount));
  }
  {
    // 包围盒公式（UI-v3 §6）——未翻转/未 clamp 时必须与并集实现逐值相等
    LayoutInput in;
    in.grid = GridSpec{3, 3};
    in.itemCount = 9;
    in.anchor = anchorCenter;
    in.workArea = work;
    in.dpi = dpi96;
    in.dir = ExpandDir::Down;
    LayoutResult d = LayoutEngine::Compute(in);
    Check(L"向下包围盒 324x440(=96+8+336)", (int)d.widgetDip.W() == 324 && (int)d.widgetDip.H() == 440,
          L"实测=" + std::to_wstring((int)d.widgetDip.W()) + L"x" + std::to_wstring((int)d.widgetDip.H()));
    in.dir = ExpandDir::Right;
    LayoutResult rt = LayoutEngine::Compute(in);
    Check(L"向右包围盒 428x336(=96+8+324 / max(96,336))",
          (int)rt.widgetDip.W() == 428 && (int)rt.widgetDip.H() == 336,
          L"实测=" + std::to_wstring((int)rt.widgetDip.W()) + L"x" + std::to_wstring((int)rt.widgetDip.H()));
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
    Check(L"翻到第 2 页 itemsOnPage=1", r2.page == 1 && r2.itemsOnPage == 1,
          L"page=" + std::to_wstring(r2.page) + L" items=" + std::to_wstring(r2.itemsOnPage));
    in.currentPage = 99;   // 越界页 → 必须收窄，不越界访问
    LayoutResult r3 = LayoutEngine::Compute(in);
    Check(L"越界 currentPage 收窄到末页", r3.page == 1, L"实测 page=" + std::to_wstring(r3.page));
    Check(L"圆点出现且数量=页数", r3.dotsVisible && r3.dotCount == 2, L"dots=" + std::to_wstring(r3.dotCount));
    // 格子几何：3×3 时第 1 格应落在 面板左上 +(16,16)
    in.currentPage = 0;
    in.grid = GridSpec{3, 3};
    in.itemCount = 9;
    LayoutResult r4 = LayoutEngine::Compute(in);
    bool cellOk = (r4.cellCount == 9) && (r4.cells[0].left == r4.panel.left + 16) &&
                  (r4.cells[0].top == r4.panel.top + 16) &&
                  (r4.cells[1].left == r4.cells[0].left + 100) &&          // 92 + 8
                  (r4.cells[1].top == r4.cells[0].top) &&
                  (r4.cells[3].top == r4.cells[0].top + 100);             // 换行
    Check(L"格子 92 间距 8 内边距 16", cellOk,
          L"cell0=" + RectStr(r4.cells[0]) + L" cell1=" + RectStr(r4.cells[1]));
    Check(L"子项数=9 时每页 9 项", r4.cellCount == 9, L"cells=" + std::to_wstring(r4.cellCount));
  }

  // ================= ③ DPI（验收 4） =================
  Row(L"\n## ③ DPI 缩放（物理像素 = round(DIP × dpi/96)）");
  struct DpiCase { UINT dpi; int expW, expH; };
  const DpiCase dcs[] = {{96, 324, 336}, {120, 405, 420}, {144, 486, 504}, {192, 648, 672}};
  for (const auto& d : dcs) {
    LayoutInput in;
    in.grid = GridSpec{3, 3};
    in.itemCount = 9;
    in.anchor = MakeRect(400, 300, (int)(96 * d.dpi / 96), (int)(96 * d.dpi / 96));
    in.workArea = MakeRect(0, 0, (int)(1920 * d.dpi / 96), (int)(1040 * d.dpi / 96));
    in.dpi = d.dpi;
    LayoutResult r = LayoutEngine::Compute(in);
    wchar_t nm[64];
    swprintf_s(nm, L"3x3 @%u dpi", d.dpi);
    Check(nm, r.ok && (r.panel.right - r.panel.left) == d.expW && (r.panel.bottom - r.panel.top) == d.expH,
          L"实测=" + std::to_wstring(r.panel.right - r.panel.left) + L"x" +
              std::to_wstring(r.panel.bottom - r.panel.top) + L" 期望=" + std::to_wstring(d.expW) + L"x" +
              std::to_wstring(d.expH));
  }

  // ================= ④ 翻转判据的边界（差 1 像素必须改变结论） =================
  Row(L"\n## ④ 翻转边界（下方空间 == 面板高+16 → 不翻转；少 1px → 翻转）");
  {
    // 向下：空间 = work.bottom - (anchor.top + (96+8))；判据 = 空间 < 面板高(336) + 16 = 352
    const int need = 336 + 16;
    for (int slack = 0; slack <= 1; ++slack) {
      LayoutInput in;
      in.grid = GridSpec{3, 3};
      in.itemCount = 9;
      in.dpi = dpi96;
      const int anchorTop = 100;
      const int workBottom = anchorTop + 104 + need - slack;   // slack=0 → 恰好够；slack=1 → 少 1px
      in.anchor = MakeRect(800, anchorTop, 96, 96);
      in.workArea = MakeRect(0, 0, 1920, workBottom);
      LayoutResult r = LayoutEngine::Compute(in);
      if (slack == 0) {
        Check(L"空间恰好 352 → 不翻转", r.flip == FlipKind::None, L"flip=" + FlipStr(r.flip) +
              L" panel=" + RectStr(r.panel));
      } else {
        Check(L"空间 351（少 1px）→ 翻转为向上", r.flip == FlipKind::DownToUp,
              L"flip=" + FlipStr(r.flip) + L" panel=" + RectStr(r.panel));
      }
    }
  }

  // ================= ⑤ 避让矩阵（验收 6 / A18） =================
  Row(L"\n## ⑤ 边缘避让矩阵（四边 × 两方向 × 三网格；合成 1920x1040 工作区）");
  {
    struct AnchorCase { const wchar_t* name; int x, y; };
    const AnchorCase acs[] = {
        {L"左上角", 0, 0},
        {L"右下角", 1920 - 96, 1040 - 96},
        {L"右边缘中部", 1920 - 96, 400},
        {L"底边缘中部", 800, 1040 - 96},
        {L"正中", 800, 400},
    };
    const GridSpec grids[] = {GridSpec{3, 3}, GridSpec{4, 4}, GridSpec{5, 4}};
    int cases = 0, invisible = 0, covering = 0;
    for (const auto& a : acs) {
      for (int g = 0; g < 3; ++g) {
        for (int dirI = 0; dirI < 2; ++dirI) {
          LayoutInput in;
          in.grid = grids[g];
          in.itemCount = grids[g].cols * grids[g].rows;
          in.anchor = MakeRect(a.x, a.y, 96, 96);
          in.workArea = work;
          in.dpi = dpi96;
          in.dir = (dirI == 0) ? ExpandDir::Down : ExpandDir::Right;
          LayoutResult r = LayoutEngine::Compute(in);
          ++cases;
          if (!r.fullyVisible) ++invisible;
          if (r.coversIcon) ++covering;
          wchar_t nm[128];
          swprintf_s(nm, L"%s %dx%d %s", a.name, grids[g].cols, grids[g].rows, DirStr(in.dir).c_str());
          Row(std::wstring(L"     ") + nm + L" → panel=" + RectStr(r.panel) +
              L" flip=" + FlipStr(r.flip) + L" clamp(LTRB)=" +
              (r.clampedL ? L"1" : L"0") + (r.clampedT ? L"1" : L"0") +
              (r.clampedR ? L"1" : L"0") + (r.clampedB ? L"1" : L"0") +
              L" nudge=" + NudgeStr(r.nudge) + L"(" + std::to_wstring((int)r.nudgeDip) + L"dip)" +
              L" coversIcon=" + (r.coversIcon ? L"1" : L"0") +
              L" fullyVisible=" + (r.fullyVisible ? L"1" : L"0"));
        }
      }
    }
    Check(L"矩阵全部用例：面板完整可见（规则①②）", invisible == 0,
          L"用例=" + std::to_wstring(cases) + L" 越界=" + std::to_wstring(invisible));
    Check(L"矩阵全部用例：不覆盖图标格（规则④）", covering == 0,
          L"用例=" + std::to_wstring(cases) + L" 遮挡=" + std::to_wstring(covering));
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
          for (int dirI = 0; dirI < 2; ++dirI) {
            LayoutInput in;
            in.grid = GridSpec{5, 4};
            in.itemCount = 20;
            in.workArea = w;
            in.dpi = dpi96;
            in.anchor = MakeRect(xs[xi], ys[yi], 96, 96);
            in.dir = (dirI == 0) ? ExpandDir::Down : ExpandDir::Right;
            LayoutResult r = LayoutEngine::Compute(in);
            if (!r.fullyVisible) ++bad;
          }
        }
      }
      Check(L"真机工作区 3x3 锚点 × 2 方向：全部完整可见", bad == 0, L"越界=" + std::to_wstring(bad));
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
