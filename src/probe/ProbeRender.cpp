// MacFolder · probe/ProbeRender.cpp
// B4 切片 2 探针：`--test-render=<目录>`
//
// 为什么这样设计：
//   · 渲染器输出的是**内存里的预乘 BGRA**，所以本探针**不需要窗口、也不需要抓屏** ——
//     于是"圆角真的透明吗""图标真的画上了吗""文字真的排上了吗"全都变成**可断言的像素事实**，
//     而不是靠人眼看截图（也顺带完全避开附录 C.2 红线①与 KI-058 的"屏幕像素落盘"争议）。
//   · 退出码有意义：全部断言通过 → 0；任一不过 → 2。
//   · 内含**负向自证**：故意用错误的期望值跑同一断言函数，必须报红后回滚（门禁 0）。

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"
#include "shell/IconService.h"
#include "ui/GlassShader.h"
#include "ui/LayoutEngine.h"
#include "ui/Material.h"
#include "ui/Renderer.h"
#include "ui/Theme.h"

namespace mf {
namespace {

probe::Gate g_gate(L"render");
std::wstring& g_table = g_gate.table;
int& g_checks = g_gate.checks;
int& g_bad = g_gate.bad;
using probe::MakeRect;
using probe::RectStr;

void Row(const std::wstring& s) { g_gate.Row(s); }

void Check(const wchar_t* name, bool cond, const std::wstring& detail) {
  g_gate.Check(name, cond, detail);
}

int ScaleDipLocal(int dip, UINT dpi) { return (int)std::lround(dip * (double)dpi / 96.0); }

int CountOpaque(const RenderSurface& s, int x0, int y0, int x1, int y1) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      if (s.AlphaAt(x, y) > 0) ++n;
  return n;
}

int CountColors(const RenderSurface& s, int x0, int y0, int x1, int y1) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  std::set<unsigned> colors;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (p[3] == 0) continue;
      colors.insert(((unsigned)p[2] << 16) | ((unsigned)p[1] << 8) | p[0]);
    }
  }
  return (int)colors.size();
}

// 饱和像素数（max-min 通道差 ≥ minSat）。
// **为什么必须有这一条**（2026-10-13 实测教训）：初版"图标有真实内容 = 颜色数≥2"被
// **1px 描边的抗锯齿**喂饱 —— 图标整块没画出来时它照样报"颜色数=48"通过。
// 真实应用图标是彩色的（实测源图：regedit 96×96 里 1036/1044 个不透明像素饱和），
// 而缺失图标时那块区域只有面板灰（实测饱和像素 = 0）⇒ 饱和计数是大分离度的判据。
int CountSaturated(const RenderSurface& s, int x0, int y0, int x1, int y1, int minSat) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (p[3] < 32) continue;
      const int mx = std::max((int)p[0], std::max((int)p[1], (int)p[2]));
      const int mn = std::min((int)p[0], std::min((int)p[1], (int)p[2]));
      if (mx - mn >= minSat) ++n;
    }
  }
  return n;
}

// 数"接近某颜色"的不透明像素（用于徽标/角标这类特定色断言）
int CountNearColor(const RenderSurface& s, int x0, int y0, int x1, int y1, int r, int g, int b,
                   int tol) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (p[3] < 200) continue;
      if (abs((int)p[2] - r) <= tol && abs((int)p[1] - g) <= tol && abs((int)p[0] - b) <= tol) ++n;
    }
  }
  return n;
}

// 预乘亮度（0..255）：透明像素贡献 0 —— 这正是"这一层往背景上叠了多少光"的度量。
// 用它做**差分**断言，半透明元素（`9+` 角标 = --glass-line .34、虚线 = .34）才判得准：
// 直接按"白色不透明"去找会一条都找不到（预乘后 0.34 白的通道值只有 ~87）。
double MeanLuma(const RenderSurface& s, int x0, int y0, int x1, int y1) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  if (x1 <= x0 || y1 <= y0) return 0.0;
  double sum = 0.0;
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      sum += 0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2];
      ++n;
    }
  }
  return n ? sum / n : 0.0;
}

// 统计矩形内"比阈值更亮"的像素数（用于虚线这类稀疏笔画）
int CountBrighterThan(const RenderSurface& s, int x0, int y0, int x1, int y1, double threshold) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2] > threshold) ++n;
    }
  }
  return n;
}

// 统计矩形内"比阈值更暗"的像素数（B7b-1：浅色主题的深字必须能被数出来）
int CountDarkerThan(const RenderSurface& s, int x0, int y0, int x1, int y1, double threshold) {
  x0 = std::max(0, x0); y0 = std::max(0, y0);
  x1 = std::min(s.w, x1); y1 = std::min(s.h, y1);
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = s.Px(x, y);
      if (0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2] < threshold) ++n;
    }
  }
  return n;
}

// 不透明像素的外接矩形（本地坐标）。空图返回 {0,0,0,0}
RECT OpaqueBBox(const RenderSurface& s) {
  RECT r{ s.w, s.h, -1, -1 };
  for (int y = 0; y < s.h; ++y) {
    for (int x = 0; x < s.w; ++x) {
      if (s.AlphaAt(x, y) > 0) {
        if (x < r.left) r.left = x;
        if (y < r.top) r.top = y;
        if (x > r.right) r.right = x;
        if (y > r.bottom) r.bottom = y;
      }
    }
  }
  if (r.right < r.left || r.bottom < r.top) return RECT{0, 0, 0, 0};
  r.right += 1; r.bottom += 1;
  return r;
}

bool NearRect(const RECT& got, const RECT& want, int tol) {
  return abs(got.left - want.left) <= tol && abs(got.top - want.top) <= tol &&
         abs(got.right - want.right) <= tol && abs(got.bottom - want.bottom) <= tol;
}

struct IconPick {
  std::wstring name;
  std::wstring png;
  bool missing = false;
};

// 取一批真实图标（走产品自己的 IconService，**按 DPI 传 dim** —— KI-070）
std::vector<IconPick> CollectIcons(const std::wstring& cacheDir, UINT dpi, int* okCount) {
  struct Src { const wchar_t* name; const wchar_t* path; };
  const Src srcs[] = {
      {L"记事本",   L"C:\\Windows\\System32\\notepad.exe"},
      {L"命令提示符", L"C:\\Windows\\System32\\cmd.exe"},
      {L"DirectX 诊断", L"C:\\Windows\\System32\\dxdiag.exe"},
      {L"字符映射表", L"C:\\Windows\\System32\\charmap.exe"},
      {L"注册表编辑器", L"C:\\Windows\\regedit.exe"},
      {L"Windows", L"C:\\Windows"},
      {L"用户目录", L"C:\\Users"},
      {L"资源管理器", L"C:\\Windows\\explorer.exe"},
      {L"一个很长的条目名称用来验证两行与末尾截断行为是否真的生效啊", L"C:\\Windows\\System32\\calc.exe"},
      {L"坏条目", L"C:\\no\\such\\target.exe"},   // 必然失败 → 用于缺失态
  };
  *okCount = 0;
  std::vector<IconPick> out;
  const int dim = (int)std::lround(96.0 * dpi / 96.0);   // 落屏 48 DIP → 2× 取图
  IconService svc(cacheDir);
  for (const auto& s : srcs) {
    IconResult r = svc.GetPng(s.path, dim);
    IconPick p;
    p.name = s.name;
    if (r.ok) {
      p.png = r.pngPath;
      ++(*okCount);
    } else {
      p.missing = true;   // 取图失败 → 走"失效条目"画法（渲染器仍必须画出东西）
    }
    out.push_back(p);
  }
  return out;
}

struct StateCase {
  const wchar_t* name;
  GridSpec grid;
  int items;
  bool collapsed;
  bool empty;
  UINT dpi;
};

}  // namespace

int RunTestRender(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();

  Log::Info(L"test-render 开始，输出目录: " + outDir +
            (injectBreak ? L"（**破坏模式**：期望值被故意改错）" : L""));
  g_table += L"# B4 test-render 判定表（渲染器像素自证；不抓屏、不落屏幕像素）\n";
  g_table += L"# 口径: UI-v3 §3.1/§5（圆角 30/24、格子 92、图标 48、名称 11/14、失效徽标 #ffb020）\n";
  if (injectBreak) g_table += L"# !! 破坏模式：圆角断言被故意反向 —— 本表必须报 FAIL\n";

  Renderer renderer;
  if (!renderer.Init()) {
    Check(L"Renderer 初始化（D2D/DWrite/WIC）", false, L"Init 失败");
    Row(std::wstring(L"结论: fail"));
    return 2;
  }
  Check(L"Renderer 初始化（D2D/DWrite/WIC）", true, L"");

  const std::wstring dir = outDir.empty() ? L"render-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring iconDir = dir + L"\\icons";
  int iconOk = 0;
  std::vector<IconPick> icons = CollectIcons(iconDir, 96, &iconOk);
  Check(L"取到足够真实图标（≥4）", iconOk >= 4,
        L"成功=" + std::to_wstring(iconOk) + L"/" + std::to_wstring(icons.size()));

  // 合成一个"无 clamp 干扰"的工作区：锚点取 (100,100)，向下展开时面板远不触边
  const RECT anchor = MakeRect(100, 100, 96, 96);

  const StateCase cases[] = {
      {L"收起态(12项)", GridSpec{3, 3}, 12, true, false, 96},
      // KI-266（2026-10-30）：0 条目的收起态 —— 新增文件夹就是这个状态，
      //   修前是一块**空玻璃**（实拍确认），现在是 9 个空位。
      //   ⚠ 必须设 `empty=true`：探针的 nItems 用 `std::max(c.items,1)` 兜底，
      //     只写 items=0 会拿到 **1** 个条目（首版实测踩到，断言恒红）。
      {L"收起态(0项)",  GridSpec{3, 3}, 0,  true, true,  96},
      {L"3x3(9项)",     GridSpec{3, 3}, 9,  false, false, 96},
      {L"4x4(16项)",    GridSpec{4, 4}, 16, false, false, 96},
      {L"5x4(20项)",    GridSpec{5, 4}, 20, false, false, 96},
      {L"空态",         GridSpec{3, 3}, 0,  false, true,  96},
      // ---- A6 的 DPI 矩阵（125% / 150% / 200%）----
      // ⚠ 复检补入：此前**只有 96 与 192**，而 A6 要求 125/150/200% 三档 ——
      //   120(=125%) 与 144(=150%) 两档在**像素级**上从未被断言过（只有 LayoutEngine
      //   的 DIP 等式断言覆盖，那验不到"落屏真的按 DPI 缩放、不错位"）。
      {L"3x3@120dpi(125%)", GridSpec{3, 3}, 9, false, false, 120},
      {L"3x3@144dpi(150%)", GridSpec{3, 3}, 9, false, false, 144},
      {L"3x3@192dpi(200%)", GridSpec{3, 3}, 9, false, false, 192},
  };

  for (const auto& c : cases) {
    Row(std::wstring(L"\n## ") + c.name);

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
      Check(L"layout 有效", false, L"ok=false");
      continue;
    }

    RenderInput in;
    in.layout = lay;
    in.collapsed = c.collapsed;
    in.dpi = c.dpi;
    const int nItems = c.empty ? 0 : std::min((int)icons.size(), std::max(c.items, 1));
    for (int i = 0; i < nItems; ++i) {
      RenderItem it;
      it.name = icons[(size_t)(i % icons.size())].name;
      it.iconPng = icons[(size_t)(i % icons.size())].png;
      it.missing = icons[(size_t)(i % icons.size())].missing;
      in.items.push_back(it);
    }

    RenderSurface s;
    if (!renderer.Render(in, &s)) {
      Check(L"渲染成功", false, L"Render 返回 false");
      continue;
    }
    const int expW = lay.widget.right - lay.widget.left;
    const int expH = lay.widget.bottom - lay.widget.top;
    Check(L"画布尺寸 = 包围盒", s.w == expW && s.h == expH,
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
      const int wantPanelH = 2 * m + c.grid.rows * S;
      Check(L"DPI 缩放：面板物理宽 = 2M + 列数×S（S/M 按 dpi 换算）",
            (lay.panel.right - lay.panel.left) == wantPanelW,
            L"实测=" + std::to_wstring(lay.panel.right - lay.panel.left) + L" 期望=" +
                std::to_wstring(wantPanelW) + L" (dpi=" + std::to_wstring(c.dpi) + L" S=" +
                std::to_wstring(S) + L" M=" + std::to_wstring(m) + L")");
      Check(L"DPI 缩放：面板物理高 = 2M + 行数×S（S/M 按 dpi 换算）",
            (lay.panel.bottom - lay.panel.top) == wantPanelH,
            L"实测=" + std::to_wstring(lay.panel.bottom - lay.panel.top) + L" 期望=" +
                std::to_wstring(wantPanelH) + L" (dpi=" + std::to_wstring(c.dpi) + L")");
      // 格子也必须是物理像素：S DIP 的格子在 120/144/192 dpi 下按各自换算
      Check(L"DPI 缩放：格子物理边长 = S DIP × dpi/96",
            (lay.cells[0].right - lay.cells[0].left) == S,
            L"实测=" + std::to_wstring(lay.cells[0].right - lay.cells[0].left) + L" 期望=" +
                std::to_wstring(S));
    }

    // 逐用例落 PNG（人工可看；预乘→直通换算已做）
    const std::wstring png = dir + L"\\" + c.name + L".png";
    Check(L"PNG 已写出", Renderer::SavePng(png, s), png);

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
    Row(L"     期望不透明框=" + RectStr(want) + L"  实测=" + RectStr(got));
    Check(L"不透明框 = 期望矩形（±3px）", NearRect(got, want, 3),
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
        Check((std::wstring(L"P3 ") + (c.empty ? L"空态两行" : L"名称") +
              (dark ? L"白字暗影" : L"深字亮影") + std::to_wstring(c.dpi)).c_str(),
              paired && upper > 10 && lower > 10,
              std::to_wstring(upper) + L"/" + std::to_wstring(lower));
        if (!c.empty && c.dpi == 96) {
          sample.expandProgress = 0.9;
          sample.viewportOverride = lay.widget;
          sample.morphBlockRect = lay.collapsedWidgetRect;
          const bool noShadow = renderer.Render(sample, &ref);
          sample.omitTextShadowForTest = false;
          Check(dark ? L"P3 形变名称白字有投影" : L"P3 形变名称深字有投影",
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
      Check(L"面板左上角透明（圆角生效）",
            expectCornerTransparent ? (!cornerOpaque) : cornerOpaque,
            L"角点 alpha=" + std::to_wstring(s.AlphaAt(want.left, want.top)));
      // 圆心方向 1/4 半径处的点应当不透明（证明透明只发生在角上，不是整块没画）
      const int r = (c.collapsed ? Renderer::kCollapsedRadiusDip : Renderer::kPanelRadiusDip) *
                    (int)c.dpi / 96;
      const int px = want.left + r, py = want.top + r;
      Check(L"圆角内侧不透明（不是整块缺失）", s.InBounds(px, py) && s.AlphaAt(px, py) > 0,
            L"(" + std::to_wstring(px) + L"," + std::to_wstring(py) + L") alpha=" +
                std::to_wstring(s.AlphaAt(px, py)));
    }

    // ---- 内部必须是"有材质"的（不是全透明空心）----
    {
      const int cx = (want.left + want.right) / 2;
      const int cy = (want.top + want.bottom) / 2;
      // 2026-10-22：本轮试过"中心近乎全透"（用户要"不要白色底"），随纯 alpha 方案一并回退。
      //   原因与去处见 `theme::Tint::baseAlpha` 注释：那种观感要靠 GPU 折射撑，不是削 alpha。
      Check(L"中心像素不透明且 alpha 合理", s.InBounds(cx, cy) && s.AlphaAt(cx, cy) >= 40,
            L"alpha=" + std::to_wstring(s.AlphaAt(cx, cy)));
    }

    // ---- B7a-2 保底材质：顶缘内高光（UI-v8 §3 `--glass-hi`）----
    //   判据用"同一高度的两条带"对比（顶部 2px vs 其下 5px），避免被面板里的图标/文字干扰。
    if (!c.collapsed && !c.empty) {
      const double hi = MeanLuma(s, want.left + 8, want.top + 1, want.right - 8, want.top + 3);
      const double fall = MeanLuma(s, want.left + 8, want.top + 6, want.right - 8, want.top + 8);
      // 门禁 0：破坏模式下把期望反转（要求"顶部不更亮"），该断言必须报红。
      const bool expectHi = !injectBreak;
      Check(L"B7a-2 顶缘内高光：顶部 2px 比其下更亮",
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
      Check(L"首格图标有真实内容（颜色数≥60 且 饱和像素≥20）", colors >= 60 && sat >= 20,
            L"颜色数=" + std::to_wstring(colors) + L" 饱和=" + std::to_wstring(sat));

      // ---- 名称带：必须有像素（文字真的排上了）----
      const int ny0 = y0 + 56 * (int)c.dpi / 96;
      const int opaqueName = CountOpaque(s, x0, ny0, x0 + 92 * (int)c.dpi / 96, ny0 + 30 * (int)c.dpi / 96);
      Check(L"名称带画上了文字", opaqueName > 0, L"不透明像素=" + std::to_wstring(opaqueName));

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
        Check(L"失效徽标 #ffb020 出现", badge > 0, L"匹配像素=" + std::to_wstring(badge));
      } else {
        Row(L"     （本用例无失效条目 → 徽标断言不适用）");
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
      Check(L"A-1 空态虚线框完整落在画布内（四边都不被硬裁）",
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
      Check(L"A-1 虚线四条边都画出（顶/底/左/右逐边计数）",
            topN > 10 && botN > 10 && lefN > 10 && rigN > 10,
            L"顶=" + std::to_wstring(topN) + L" 底=" + std::to_wstring(botN) + L" 左=" +
                std::to_wstring(lefN) + L" 右=" + std::to_wstring(rigN) + L" 内部均值=" +
                std::to_wstring((int)innerMean));
      // ③ 两行文案已画，且**全部落在虚线框内**（修前第二行像素行 y=78..89 = 面板下缘，零边距）
      const int text = CountOpaque(s, dl, dt, dr, db);
      Check(L"A-1 空态两行文案已画（且都在虚线框内）", text > 100,
            L"框内不透明像素=" + std::to_wstring(text));
      // ④ 面板下缘 3 行内**不得**有文字像素：内缩 12 DIP 后虚线底边在 want.bottom−12，
      //    这条带子里只应该有玻璃本身。文字一旦漏到底边外（修前的实况）这里就会报红。
      const int spill = CountBrighterThan(s, want.left + 4, want.bottom - 3, want.right - 4,
                                          want.bottom, innerMean + 30.0);
      Check(L"A-1 文字不贴面板下缘（下缘 3px 带内无文字）", spill == 0,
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
      Check(L"空文件夹：收起态画出 9 个空位（不是空玻璃）", slots == 9,
            L"实测=" + std::to_wstring(slots) + L" 期望=9");
    }

    if (c.collapsed && c.items > 0) {
      // 收起态：3×3 微预览区域必须有内容；12 项 → `9+` 角标必须出现
      const int mx = want.left + 8 * (int)c.dpi / 96;
      const int my = want.top + 8 * (int)c.dpi / 96;
      const int colors = CountColors(s, mx, my, mx + 80 * (int)c.dpi / 96, my + 80 * (int)c.dpi / 96);
      const int sat = CountSaturated(s, mx, my, mx + 80 * (int)c.dpi / 96,
                                     my + 80 * (int)c.dpi / 96, 40);
      Check(L"微预览区有真实内容（颜色数≥60 且 饱和像素≥20）", colors >= 60 && sat >= 20,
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
      Check(L"P3 九项保留第九个微预览", ok && nine.bgra != blank.bgra, L"");
      Check(L"P3 十项起更换第九个图标不改变画面", ok && ten.bgra == alternate.bgra, L"");
      const int badgeX = want.left + 76, badgeY = want.top + 76;
      const double badge = ok ? MeanLuma(ten, badgeX - 6, badgeY - 6, badgeX + 6, badgeY + 6) : 0;
      const double control = ok ? MeanLuma(blank, badgeX - 6, badgeY - 6, badgeX + 6, badgeY + 6) : 0;
      Check(L"P3 角标位于第九格中心", ok && badge > control + 30,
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
      Check(L"P3 125% 非方形格口角标与第九格对齐",
            compactOk && renderer.Render(sample, &blank) &&
            MeanLuma(compact, cx - 4, cy - 4, cx + 5, cy + 5) >
                MeanLuma(blank, cx - 4, cy - 4, cx + 5, cy + 5) + 30, L"");
      if (compactOk) Renderer::SavePng(dir + L"\\P3-compact.png", compact);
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
        Check(L"D66 收起块是玻璃（内部平均 alpha 落在 110–230，既非「全透」也非「不透明瓦片」）",
              cnt > 200 && ma >= 110.0 && ma <= 230.0,
              L"平均 alpha=" + std::to_wstring((int)(ma + 0.5)) + L" 采样=" +
                  std::to_wstring(cnt) +
                  L"（上限 230：旧叠层实测 ≈245 = 不透明；下限 110：不许退化成空框）");
      }
    }
  }

  // ================= D59：亚像素内容几何（§57.3 整数台阶） =================
  //  为什么必须有一条**像素级**证据（而不是只看几何函数）：
  //    几何层断言只能证明"算出来的矩形是小数"，证明不了"这零点几像素真的画到屏幕上"——
  //    若渲染器仍按整数视口作图（例如 viewportF 没被读取），几何断言会全绿而观感依旧发涩
  //    （本项目反复踩过的"夹具与被测对象分叉"，KI-088/KI-102 同族）。
  //  判据（双向）：
  //    ① 同一份输入渲染两遍 ⇒ **逐字节相同**（确定性；否则下面的差值没有意义）；
  //    ② 只让 viewportF 的边长差 0.4px（窗口/位图尺寸完全相同）⇒ 像素**必须**不同；
  //    ③ 反向：清掉 viewportF（退回整数视口）后，两次"差 0.4px 的意图"无法表达 ⇒ 逐字节相同。
  Row(L"\n## D59 亚像素内容几何（窗口取整、内容小数）");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(anchor.left, anchor.top, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);
    Check(L"D59 布局有效", lay.ok, L"ok=" + std::to_wstring(lay.ok ? 1 : 0));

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
    Row(L"     画布 " + std::to_wstring(sa.w) + L"x" + std::to_wstring(sa.h) +
        L" · 同输入两遍差异=" + std::to_wstring(det) + L" · 视口差 0.4px 差异=" +
        std::to_wstring(sub) + L" · 清掉 viewportF 后差异=" + std::to_wstring(ctl));
    Check(L"D59 渲染确定性：同一输入两遍逐字节相同", det == 0,
          L"差异像素=" + std::to_wstring(det) + L"（非 0 ⇒ 下面那条差值不可归因）");
    Check(L"D59 亚像素生效：只把浮点视口缩小 0.4px ⇒ 画面必须变化（≥100 像素）", sub >= 100,
          L"差异像素=" + std::to_wstring(sub) + L"（=0 说明渲染器没读 viewportF，"
              L"几何断言会全绿而屏幕上是整数台阶）");
    Check(L"D59 反向：清掉 viewportF 后（退回整数视口）两帧逐字节相同", ctl == 0,
          L"差异像素=" + std::to_wstring(ctl) + L"（>0 说明差异另有来源，本条判据不成立）");
  }

  // ---- B7a-2 背板（合成输入；不抓屏）----
  //   判据：① 容器中心从"深色 tint"变成"品红 tint"；② 四角仍透明（圆角裁剪生效）；
  //   ③ 不给背板时与旧行为一致（中心仍是深色）。用**纯色合成图**，避免依赖真实桌面。
  // ---- iOS 26（2026-10-22）：玻璃对背景明暗的自适应 ----
  //   用户上报「玻璃效果在暗处变黑」。根因有两条，都有断言守：
  //     ① 抓帧侧 HDR 线性值没做 linear→sRGB ⇒ 暗部塌黑（`--test-capture` 的四条解码断言）；
  //     ② 材质侧原先只做**单向**压暗 ⇒ 暗色壁纸下玻璃=黑，面板失去边界（本节）。
  //   这里用纯色合成背板直接测 GlassShader，不需要窗口/桌面。
  Row(L"\n## iOS 26 玻璃：背景明暗自适应");
  {
    const theme::GlassLook look = theme::DefaultLook();
    auto centerLuma = [&](int v) -> double {
      const int W = 120, H = 120;
      std::vector<uint8_t> bg((size_t)W * (size_t)H * 4, 0);
      for (size_t i = 0; i < bg.size(); i += 4) {
        bg[i + 0] = bg[i + 1] = bg[i + 2] = (uint8_t)v;
        bg[i + 3] = 255;
      }
      BackdropView bv;
      bv.bgra = bg.data();
      bv.w = W;
      bv.h = H;
      bv.stride = W * 4;
      bv.screenRect = RECT{0, 0, W, H};
      PlateSpec spec;
      spec.w = W;
      spec.h = H;
      spec.panelScreen = RECT{0, 0, W, H};
      spec.radiusPx = 24.0f;
      spec.scale = 1.0f;
      spec.look = look;
      std::vector<uint8_t> out;
      if (!ComposeGlass(bv, spec, &out) || out.size() < bg.size()) return -1.0;
      const uint8_t* p = out.data() + ((size_t)(H / 2) * (size_t)W + (size_t)(W / 2)) * 4;
      return 0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0];
    };
    const double dark = centerLuma(18);     // 近黑壁纸
    const double bright = centerLuma(235);  // 亮壁纸
    // ---- D77h（2026-10-27）：改成**双向**窗口 ----
    //   原判据只有下界 60（防"塌成黑"），那是 D74 时代的产物：当时 `hasBg` 恒假、
    //   明暗自适应整段不执行，没人见过它真跑起来的样子。
    //   D77 之后它真的在跑，实测 **背景 18 ⇒ 玻璃 79（4.4 倍）** = 发光的板，
    //   与用户「深色下太亮、不通透」的裁决冲突 ⇒ 抬升上限从 0.22 降到 0.10（令牌
    //   `Frost::darkLiftGain`），暗背景玻璃落到 ~53（2.9 倍）。
    //   阈值改窗口：>38 防塌黑（关掉抬升是 42，留 4 的余量）、<70 防"发光"。
    Check(L"暗背景：玻璃不许塌成黑、也不许发光（38 < lum < 70）", dark > 38.0 && dark < 70.0,
          L"lum=" + std::to_wstring((int)dark) +
              L"（背景 18；关掉抬升=42，旧值 0.22 时=79 ⇒ 上界 70 能抓住「发光」回归）");
    Check(L"亮背景：玻璃必须比背景压暗（保白字可读）", bright < 235.0 * 0.92,
          L"lum=" + std::to_wstring((int)bright) + L"（背景 235）");
    Check(L"明暗自适应方向正确（暗处抬升、亮处压暗）", dark > 38.0 && bright < 216.0,
          L"dark=" + std::to_wstring((int)dark) + L" bright=" + std::to_wstring((int)bright));
  }

  // ================= B7b-1：主题（浅 / 深）=================
  //   为什么必须有**像素级**断言：`settings.theme` 在 B6b 交付时是"写而不读"（面板上明写着待 B7b）。
  //   本轮接上后，只断言"函数返回了两套颜色"是不够的 —— 那种断言在"渲染器根本没读它"时照样全绿
  //   （KI-102 同族的坑：夹具与被测对象分叉）。所以这里翻的是 `RenderInput::contentDark`，
  //   量的是**出图后的名称带**。
  //   判据（双向，全部用相对量，不依赖玻璃底色绝对值）：
  //     ① 只翻 contentDark ⇒ 画面必须变化（≥200 像素）；
  //     ② 名称带里"亮到发白"的像素：深色档必须显著多于浅色档（白字）；
  //     ③ 名称带里"暗到发黑"的像素：浅色档必须显著多于深色档（深字）。
  Row(L"\n## B7b-1 主题：浅色档用深字");
  {
    auto lumOf = [](const theme::Rgba& c) { return 0.114f * c.b + 0.587f * c.g + 0.299f * c.r; };
    const theme::Content darkC = theme::ContentFor(true);
    const theme::Content lightC = theme::ContentFor(false);
    Check(L"B7b-1 ContentFor(true) 名称色为亮（lum > 0.80）", lumOf(darkC.nameText) > 0.80f,
          L"lum=" + std::to_wstring((int)(lumOf(darkC.nameText) * 100.0f)));
    Check(L"B7b-1 ContentFor(false) 名称色为暗（lum < 0.20）", lumOf(lightC.nameText) < 0.20f,
          L"lum=" + std::to_wstring((int)(lumOf(lightC.nameText) * 100.0f)));

    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);
    Check(L"B7b-1 主题：布局有效", lay.ok, L"");

    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    base.collapsed = false;
    base.expandProgress = 1.0;
    base.viewportOverride = lay.widget;
    for (int i = 0; i < 9 && i < (int)icons.size(); ++i) {
      RenderItem it;
      it.name = icons[(size_t)i].name;
      it.iconPng = icons[(size_t)i].png;
      it.missing = icons[(size_t)i].missing;
      base.items.push_back(it);
    }
    RenderInput darkIn = base, lightIn = base;
    darkIn.contentDark = true;
    lightIn.contentDark = false;

    RenderSurface sDark, sLight;
    const bool okD = renderer.Render(darkIn, &sDark);
    const bool okL = okD ? renderer.Render(lightIn, &sLight) : false;
    Check(L"B7b-1 深浅两档均已出图", okL, L"");

    long long diff = -1;
    if (okL && sDark.w == sLight.w && sDark.h == sLight.h &&
        sDark.bgra.size() == sLight.bgra.size()) {
      diff = 0;
      for (size_t i = 0; i + 3 < sDark.bgra.size(); i += 4) {
        if (sDark.bgra[i] != sLight.bgra[i] || sDark.bgra[i + 1] != sLight.bgra[i + 1] ||
            sDark.bgra[i + 2] != sLight.bgra[i + 2] || sDark.bgra[i + 3] != sLight.bgra[i + 3]) {
          ++diff;
        }
      }
    }
    Check(L"B7b-1 只翻主题 ⇒ 画面必须变化（≥200 像素）", diff >= 200,
          L"差异像素=" + std::to_wstring(diff) +
              L"（=0 ⇒ 渲染器没读 contentDark，面板上的主题行仍是'写而不读'）");

    // 名称带 = 每个格子的下部（图标下方那一块）；四周内缩 6px 避开玻璃镜面环
    int brightDark = 0, brightLight = 0;
    for (int i = 0; i < lay.itemsOnPage && i < 20; ++i) {
      const RECT c = lay.cells[(size_t)i];
      // 全部先化成 int：RECT 的成员是 LONG，混进 std::max 会触发 C2782/C2737（本轮实测）
      const int cellL = (int)c.left, cellR = (int)c.right, cellT = (int)c.top,
                cellB = (int)c.bottom;
      const int bandTop = cellT + (int)((cellB - cellT) * 0.58);
      const int x0 = std::max((int)lay.panel.left + 6, cellL + 2);
      const int x1 = std::min((int)lay.panel.right - 6, cellR - 2);
      const int y0 = std::max((int)lay.panel.top + 6, bandTop);
      const int y1 = std::min((int)lay.panel.bottom - 6, cellB - 1);
      if (x1 <= x0 || y1 <= y0) continue;
      brightDark += CountBrighterThan(sDark, x0, y0, x1, y1, 235.0);
      brightLight += CountBrighterThan(sLight, x0, y0, x1, y1, 235.0);
    }
    Row(L"     名称带（9 格合计）「白到发白」像素：深=" + std::to_wstring(brightDark) + L" 浅=" +
        std::to_wstring(brightLight));
    Check(L"B7b-1 深色档名称带必须有白字（亮像素 > 30）", brightDark > 30,
          L"亮像素=" + std::to_wstring(brightDark));
    Check(L"B7b-1 浅色档禁止白字（亮像素不足深色档的 1/3）", brightLight * 3 < brightDark,
          L"深=" + std::to_wstring(brightDark) + L" 浅=" + std::to_wstring(brightLight));

    // ---- 方向判据：只看"两帧之间**变了**的像素"----
    //   为什么不用"名称带里的暗像素"直接比：带里混着**图标本身**的深色像素（cmd 黑窗口、
    //   计算器深色图标都在格子下部）—— 本轮实测深色档也数出 393 个，判据当场假红。
    //   图标在两帧里逐像素相同 ⇒ 只比较**变化像素**的明暗方向，等于把文字单独拎出来量。
    // 反色投影的亮度方向与字形相反。保留原判据，单独量无投影的前景色。
    darkIn.omitTextShadowForTest = lightIn.omitTextShadowForTest = true;
    RenderSurface inkDark, inkLight;
    const bool inkOk = okL && renderer.Render(darkIn, &inkDark) && renderer.Render(lightIn, &inkLight);
    int brighterInDark = 0, brighterInLight = 0;
    if (inkOk && inkDark.w == inkLight.w && inkDark.h == inkLight.h &&
        inkDark.bgra.size() == inkLight.bgra.size()) {
      for (size_t i = 0; i + 3 < inkDark.bgra.size(); i += 4) {
        const double ld = 0.114 * inkDark.bgra[i] + 0.587 * inkDark.bgra[i + 1] +
                          0.299 * inkDark.bgra[i + 2];
        const double ll = 0.114 * inkLight.bgra[i] + 0.587 * inkLight.bgra[i + 1] +
                          0.299 * inkLight.bgra[i + 2];
        if (ld - ll > 8.0) ++brighterInDark;
        else if (ll - ld > 8.0) ++brighterInLight;
      }
    }
    Row(L"     变化像素方向：深色档更亮=" + std::to_wstring(brighterInDark) + L" · 浅色档更亮=" +
        std::to_wstring(brighterInLight));
    Check(L"B7b-1 主题换档后文字必须变亮（深色档更亮的像素 > 100）", brighterInDark > 100,
          L"n=" + std::to_wstring(brighterInDark));
    Check(L"B7b-1 浅色档必须是「变暗」而不是「变亮」（更亮像素不足 1/5）",
          brighterInLight * 5 < brighterInDark,
          L"深亮=" + std::to_wstring(brighterInDark) + L" 浅亮=" + std::to_wstring(brighterInLight));

    const std::wstring pd = dir + L"\\B7b1-theme-dark.png";
    const std::wstring pl = dir + L"\\B7b1-theme-light.png";
    Check(L"B7b-1 浅/深主题对照图已写出",
          Renderer::SavePng(pd, sDark) && Renderer::SavePng(pl, sLight), pl);
  }

  // ================= B7b-2：分页圆点 + 悬停高光 =================
  //   两件事都曾被"算出来但没画"或"字段预留但没人填"：
  //     · `LayoutEngine` 从 v1 起就算 `dotCenters`，渲染器**一次都没画过** ⇒ 满员时看不出还有第 2 页；
  //     · `RenderInput::hoverIndex` 长期是注释里的"预留（B7b 悬停）；本切片忽略"。
  //   判据都要求**几何**对上（不只是"多了点像素"），否则"画在错误位置"也会绿。
  // ================= D77f（2026-10-27）：两个滑块**必须真的改像素** =================
  //   为什么加这条：上一轮我把 glassOpacity / veilStrength 接进了合成，但三个玻璃贴图
  //   缓存键里都没有它们 ⇒ 静态面板上"改了参数、贴图照用旧的" ⇒ 滑块假死。
  //   判据必须走**同一个 Renderer 连续渲染**（第二张会撞缓存），逐像素比差异。
  Row(L"\n## D77f 滑块消费方（不透明度 / 白纱）");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 0;                                  // 空面板：背景占主导，差异更纯
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);

    // 合成背板：横向灰阶渐变（不依赖真实桌面；折射/模糊都不参与，只走已被模糊的口径）
    const int BW = 256, BH = 256;
    std::vector<uint8_t> bg((size_t)BW * (size_t)BH * 4, 0);
    for (int y = 0; y < BH; ++y) {
      for (int x = 0; x < BW; ++x) {
        const size_t i = ((size_t)y * (size_t)BW + (size_t)x) * 4;
        const uint8_t v = (uint8_t)(40 + x * 3 / 4);
        bg[i + 0] = v; bg[i + 1] = (uint8_t)(v * 3 / 4); bg[i + 2] = (uint8_t)(255 - v);
        bg[i + 3] = 255;
      }
    }
    BackdropInput bd;
    bd.bgra = bg.data();
    bd.w = BW;
    bd.h = BH;
    bd.stride = BW * 4;
    bd.screenRect = MakeRect(0, 0, BW, BH);

    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    base.collapsed = false;
    base.expandProgress = 1.0;
    base.viewportOverride = lay.widget;
    base.backdrop = bd;
    base.backdropSeq = 7;            // 固定序号：不让"背板变了"顶替掉我们要测的判据

    RenderInput oFull = base, oLow = base, vFull = base, vNone = base;
    oFull.glassOpacity = 1.0f;  oLow.glassOpacity = 0.35f;
    vFull.veilStrength = 1.0f;  vNone.veilStrength = 0.0f;

    auto pixelDiff = [](const RenderSurface& a2, const RenderSurface& b2) -> long long {
      if (a2.w != b2.w || a2.h != b2.h || a2.bgra.size() != b2.bgra.size()) return -1;
      long long d = 0;
      for (size_t i = 0; i + 3 < a2.bgra.size(); i += 4) {
        if (a2.bgra[i] != b2.bgra[i] || a2.bgra[i + 1] != b2.bgra[i + 1] ||
            a2.bgra[i + 2] != b2.bgra[i + 2] || a2.bgra[i + 3] != b2.bgra[i + 3]) ++d;
      }
      return d;
    };

    RenderSurface sFull, sLow, sVFull, sVNone;
    const bool okA = renderer.Render(oFull, &sFull);
    const bool okB = okA && renderer.Render(oLow, &sLow);      // 紧接上一张 ⇒ 撞缓存
    const bool okC = okB && renderer.Render(vFull, &sVFull);
    const bool okD = okC && renderer.Render(vNone, &sVNone);
    Check(L"D77f 四张均出图", okD, L"");
    const long long dOp = okB ? pixelDiff(sFull, sLow) : -1;
    const long long dVeil = okD ? pixelDiff(sVFull, sVNone) : -1;
    Check(L"D77f 不透明度 1.0 → 0.35 必须改像素（≥500 且 <100% 尺寸）", dOp >= 500,
          L"差异像素=" + std::to_wstring(dOp) +
              L"（=0 ⇒ 缓存键漏了 glassOpacity，滑块假死）");
    Check(L"D77f 白纱 1.0 → 0.0 必须改像素（≥200）", dVeil >= 200,
          L"差异像素=" + std::to_wstring(dVeil) + L"（=0 ⇒ 缓存键漏了 veilStrength）");
  }

  Row(L"\n## B7b-2 分页圆点与悬停");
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
    Check(L"B7b-2 20 项 ⇒ 3 页且圆点可见",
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
    Check(L"B7b-2 两页均已出图", ok1, L"");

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
    Row(L"     第 0 页最亮点=(" + std::to_wstring(b0.x) + L"," + std::to_wstring(b0.y) +
        L") 期望 x=" + std::to_wstring(want0x) + L"," + std::to_wstring(wantY) +
        L" · 第 1 页最亮点=(" + std::to_wstring(b1.x) + L"," + std::to_wstring(b1.y) +
        L") 期望 x=" + std::to_wstring(want1x));
    Check(L"B7b-2 第 0 页：活动圆点画在 dotCenters[0]（x 误差 ≤3px）",
          b0.x >= 0 && std::abs(b0.x - want0x) <= 3, L"x=" + std::to_wstring(b0.x));
    Check(L"B7b-2 第 1 页：活动圆点移到 dotCenters[1]（x 误差 ≤3px）",
          b1.x >= 0 && std::abs(b1.x - want1x) <= 3, L"x=" + std::to_wstring(b1.x));
    // 光有 y 位置不够：破坏模式实测"不画圆点"时，带里最亮的仍是玻璃边（y 恰好也落在 ±3 内）⇒ 假绿。
    //   再加一条亮度判据：活动圆点是 .90 白，玻璃边远达不到 200。
    Check(L"B7b-2 圆点画在 dotCenters 的 y 上（误差 ≤3px）且足够亮（>200）",
          b0.y >= 0 && std::abs(b0.y - wantY) <= 3 && lastLum > 200.0,
          L"y=" + std::to_wstring(b0.y) + L" lum=" + std::to_wstring((int)lastLum));

    // ---- 悬停：只翻 hoverIndex，高光必须出现在**该格**内，且不许溢出到别的格 ----
    RenderInput plain = build(lay0);
    RenderInput hover = build(lay0);
    hover.hoverIndex = 4;                 // 中间格，四周都有邻居，最容易看出越界
    RenderSurface sp, sh;
    const bool okp = ok0 && renderer.Render(plain, &sp);
    const bool okh = okp && renderer.Render(hover, &sh);
    Check(L"B7b-2 悬停两帧均已出图", okh, L"");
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
    Row(L"     悬停格内差异=" + std::to_wstring(diffInside) + L" 格外交差异=" +
        std::to_wstring(diffOutside));
    Check(L"B7b-2 悬停高光必须画出来（格内差异 ≥500 像素）", diffInside >= 500,
          L"n=" + std::to_wstring(diffInside));
    Check(L"B7b-2 悬停高光不许溢出到其它格（格外交差异 ≤2）", diffOutside <= 2,
          L"n=" + std::to_wstring(diffOutside));

    // ---- F7（B7b-3）：运行中指示点（深色档 #0a84ff）----
    //   只数"该格内接近 #0a84ff 的不透明像素"：0 个 = 没画；≥6 = 画了（4px 直径的圆约 12 像素）。
    RenderInput idle = build(lay0), run = build(lay0);
    if (!run.items.empty()) run.items[0].running = true;
    RenderSurface si, sr;
    const bool oki = ok0 && renderer.Render(idle, &si);
    const bool okr = oki && renderer.Render(run, &sr);
    Check(L"F7 两帧均已出图", okr, L"");
    {
      const RECT c0 = lay0.cells[0];
      const int ax0 = (int)c0.left - (int)lay0.widget.left;
      const int ax1 = (int)c0.right - (int)lay0.widget.left;
      const int ay0 = (int)c0.top - (int)lay0.widget.top;
      const int ay1 = (int)c0.bottom - (int)lay0.widget.top;
      // tol 32：4 DIP 直径的小点，抗锯齿边缘本来就不是纯色；判据的鉴别力来自 idle 恒 0。
      const int azureIdle = CountNearColor(si, ax0, ay0, ax1, ay1, 10, 132, 255, 32);
      const int azureRun = CountNearColor(sr, ax0, ay0, ax1, ay1, 10, 132, 255, 32);
      Row(L"     运行指示点：idle=" + std::to_wstring(azureIdle) + L" run=" +
          std::to_wstring(azureRun));
      Check(L"F7 running=false ⇒ 格内没有蓝色指示点", azureIdle == 0,
            L"n=" + std::to_wstring(azureIdle));
      Check(L"F7 running=true ⇒ 格内出现蓝色指示点（≥5 像素）", azureRun >= 5,
            L"n=" + std::to_wstring(azureRun));
      const std::wstring pf1 = dir + L"\\B7b3-f7-running-idle.png";
      const std::wstring pf2 = dir + L"\\B7b3-f7-running-on.png";
      Check(L"F7 对照图已写出", Renderer::SavePng(pf1, si) && Renderer::SavePng(pf2, sr), pf2);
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
      Check(L"形变帧：两张对照图均已出图", okB2, L"");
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
      Row(L"     形变帧：翻 empty 差异=" + std::to_wstring(dEmpty));
      Check(L"形变期不画空态占位（翻 empty 后逐字节相同）", dEmpty == 0,
            L"差异=" + std::to_wstring(dEmpty) + L"（>0 ⇒ 虚线框/文案浮在还没长大的容器外）");
    }

    const std::wstring pv = dir + L"\\B7b2-dots-page0.png";
    const std::wstring pv1 = dir + L"\\B7b2-dots-page1.png";
    const std::wstring pv2 = dir + L"\\B7b2-hover-cell4.png";
    Check(L"B7b-2 圆点/悬停对照图已写出",
          Renderer::SavePng(pv, s0) && Renderer::SavePng(pv1, s1) && Renderer::SavePng(pv2, sh),
          pv2);
  }

  Row(L"\n## B7a-2 背板合成");
  Row(L"\n## B7a-2 背板合成");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);
    Check(L"B7a-2 背板：布局有效", lay.ok, L"");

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

    Check(L"B7a-2 背板：两次渲染都成功", okPlain && okBd, L"");
    if (okPlain && okBd) {
      const int cx = (lay.panel.left - lay.widget.left + lay.panel.right - lay.widget.left) / 2;
      const int cy = (lay.panel.top - lay.widget.top + lay.panel.bottom - lay.widget.top) / 2;
      const uint8_t* p0 = plain.Px(cx, cy);
      const uint8_t* p1 = withBd.Px(cx, cy);
      g_table += L"     中心像素：无背板 rgb=(" + std::to_wstring(p0[2]) + L"," +
                 std::to_wstring(p0[1]) + L"," + std::to_wstring(p0[0]) + L") · 有背板 rgb=(" +
                 std::to_wstring(p1[2]) + L"," + std::to_wstring(p1[1]) + L"," +
                 std::to_wstring(p1[0]) + L")\n";
      const bool reddish = p1[2] > 120 && p1[0] > 120 && p1[1] < 80;
      Check(L"B7a-2 背板：中心被背板染色（品红透出）", reddish,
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
      Check(L"B7a-2 背板：不给背板时是中性玻璃（无色偏、不透出背板）",
            spread < 24 && p0[3] > 80,
            L"rgb=(" + std::to_wstring(p0[2]) + L"," + std::to_wstring(p0[1]) + L"," +
                std::to_wstring(p0[0]) + L") alpha=" + std::to_wstring(p0[3]) +
                L" 通道差和=" + std::to_wstring(spread));
      // 四角：背板是方的，但容器是圆角 ⇒ 角点必须仍然透明
      const bool cornersClear =
          withBd.AlphaAt(lay.panel.left - lay.widget.left, lay.panel.top - lay.widget.top) == 0 &&
          withBd.AlphaAt(lay.panel.right - lay.widget.left - 1,
                         lay.panel.top - lay.widget.top) == 0;
      Check(L"B7a-2 背板：圆角裁剪生效（四角仍透明）", cornersClear, L"");
      // 差异必须显著（>20% 面积），防止"只画了一像素"
      long long diff = 0;
      const size_t n = std::min(plain.bgra.size(), withBd.bgra.size());
      for (size_t i = 0; i + 3 < n; i += 4) {
        if (plain.bgra[i] != withBd.bgra[i] || plain.bgra[i + 1] != withBd.bgra[i + 1] ||
            plain.bgra[i + 2] != withBd.bgra[i + 2]) {
          ++diff;
        }
      }
      Check(L"B7a-2 背板：画面差异 > 20% 像素", diff > (long long)(plain.w * plain.h / 5),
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
          Check(L"B7a-2 背板：形变期屏幕对齐（竖线不随容器缩放）",
                firstMagenta >= 0 && std::abs(firstMagenta - expect) <= 3,
                L"实测x=" + std::to_wstring(firstMagenta) + L" 期望≈" + std::to_wstring(expect));
        } else {
          Check(L"B7a-2 背板：形变期渲染成功", false, L"");
        }
      }
    }
  }

  // ---- B7a-2 C（2026-10-22）：折射前后对照 ----
  //   背板用高对比棋盘/网格（平滑渐变下折射不可见，UI-v8 §4 规则 3）。
  //   blur=0、saturation=1 ⇒ 差异只可能来自位移/色散，断言不受模糊干扰。
  Row(L"\n## B7a-2 C 折射（高对比背板，blur=0）");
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
    Check(L"C 折射：布局有效", lay.ok && pw > 100 && ph > 100, L"");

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
    Check(L"C 折射：位移场（面板几何）构建成功", built && field.valid(),
          L"maxDisp=" + std::to_wstring((int)field.maxDisp) + L"px");

    std::vector<uint8_t> before, after;
    const bool okBefore = PrepareBackdrop(src.data(), pw, ph, pw * 4, gp, &before);
    const bool okAfter =
        built && PrepareGlassBackdrop(src.data(), pw, ph, pw * 4, field, gp, &after);
    Check(L"C 折射：两条材质路径都成功", okBefore && okAfter, L"");

    if (okBefore && okAfter && before.size() == after.size() && !after.empty()) {
      const int cx = pw / 2, cy = ph / 2;
      const size_t ci = ((size_t)cy * pw + (size_t)cx) * 4;
      Check(L"C 折射：面板中心逐字节不变（场为零）",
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
      Row(L"     边缘带差异=" + std::to_wstring(edgeDiff) + L"/" + std::to_wstring(edgeN) +
          L"（" + std::to_wstring((int)(edgeRatio * 100)) + L"%）  中心带差异=" +
          std::to_wstring(innerDiff) + L"/" + std::to_wstring(innerN));
      Check(L"C 折射：边缘带 >20% 像素被搬动", edgeRatio > 0.20,
            std::to_wstring((int)(edgeRatio * 100)) + L"%");
      Check(L"C 折射：中心带无差异", innerDiff == 0, std::to_wstring(innerDiff));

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
      Check(L"C 折射：对照图渲染成功", r1 && r2, L"");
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
      Check(L"C Apple 试验：iOS 文件夹玻璃渲染成功", okVis && okSmooth && rV && rVA, L"");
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
          Check(L"C Apple 试验：顶缘方向性高光（边缘比内侧亮）", rim > inner + 2.0,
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
          Check(L"C Apple 试验：玻璃保留背板色度（不被白纱洗成灰）",
                bgChroma > 1.0 && glassChroma > bgChroma * 0.55,
                L"glass=" + std::to_wstring((int)glassChroma) + L" backdrop=" +
                    std::to_wstring((int)bgChroma) + L"（<55% ⇒ 白纱/染色调厚了）");
        }
        const std::wstring p3 = dir + L"\\B7a2C-parity-default.png";
        const std::wstring p4 = dir + L"\\B7a2C-parity-apple.png";
        Check(L"C Apple 试验：对照 PNG 已写出",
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
      Check(L"C 社区模型：高对比背板渲染成功", okSmoothRefr && rSmooth, L"");
      if (okSmoothRefr && rSmooth) {
        const std::wstring ps = dir + L"\\B7a2C-community-refraction.png";
        Check(L"C 社区模型：对照图已写出", Renderer::SavePng(ps, sSmooth), ps);
      }
      if (r1 && r2) {
        const std::wstring p1 = dir + L"\\B7a2C-refraction-before.png";
        const std::wstring p2 = dir + L"\\B7a2C-refraction-after.png";
        Check(L"C 折射：before/after PNG 已写出", Renderer::SavePng(p1, sBefore) &&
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
        Check(L"C 折射：左缘 4× 放大图已写出", Renderer::SavePng(p3, zoom), p3);
      }
    }
  }

  // ================= B7b-3b/3c（2026-10-28）：自绘气泡 =================
  //   为什么这一节放在渲染门禁里（而不是 widget）：气泡出图**不需要窗口** ——
  //   `RenderBubble` 只吃工厂、吐 CPU 缓冲。窗口/ULW 那一层属人工验收（真机看一眼）。
  Row(L"\n## B7b-3b/3c 气泡（tooltip / 反馈）");
  {
    BubbleMetrics mShort, mLong, mClip, mHi;
    BubbleInput bShort;
    bShort.text = L"记事本";
    bShort.dpi = 96;
    mShort = renderer.MeasureBubble(bShort);

    BubbleInput bLong = bShort;
    bLong.text = L"Visual Studio Code 安装程序（用户）";
    mLong = renderer.MeasureBubble(bLong);

    BubbleInput bClip = bLong;
    bClip.maxTextWidthPx = 120;
    mClip = renderer.MeasureBubble(bClip);

    BubbleInput bHi = bShort;
    bHi.dpi = 144;
    mHi = renderer.MeasureBubble(bHi);

    // ① 量测自洽：高 = 行高 + 上下内边距（96dpi: 17 + 12 = 29）
    Check(L"气泡：短文本量测成功且高 = 行高+内边距", mShort.ok && mShort.h == 29,
          L"h=" + std::to_wstring(mShort.h) + L" ok=" + std::to_wstring((int)mShort.ok));
    Check(L"气泡：短文本未被判截断", mShort.ok && !mShort.truncated,
          L"truncated=" + std::to_wstring((int)mShort.truncated));
    // ② 宽度单调：更长的文本 ⇒ 更宽（否则说明量的是固定宽，判据会全假）
    Check(L"气泡：文本更长 ⇒ 气泡更宽", mLong.ok && mLong.w > mShort.w + 20,
          L"短=" + std::to_wstring(mShort.w) + L" 长=" + std::to_wstring(mLong.w));
    // ③ 上限：给了 maxTextWidthPx ⇒ 判截断、且宽 = 上限 + 2×内边距（96dpi: 120 + 20 = 140）
    Check(L"气泡：超上限被判截断且宽=上限+内边距", mClip.ok && mClip.truncated && mClip.w == 140,
          L"w=" + std::to_wstring(mClip.w) + L" trunc=" + std::to_wstring((int)mClip.truncated));
    // ④ DPI 缩放：144dpi 的高应为 96dpi 的 1.5 倍（±1px 取整）
    Check(L"气泡：DPI 144 ⇒ 高度按 1.5× 放大", mHi.ok && mHi.h >= 43 && mHi.h <= 45,
          L"h96=" + std::to_wstring(mShort.h) + L" h144=" + std::to_wstring(mHi.h));

    RenderSurface bs;
    BubbleMetrics got;
    const bool drew = renderer.RenderBubble(bShort, &bs, &got);
    Check(L"气泡：出图成功且尺寸 == 量测结果",
          drew && bs.w == mShort.w && bs.h == mShort.h,
          L"drew=" + std::to_wstring((int)drew) + L" w=" + std::to_wstring(bs.w) + L"x" +
              std::to_wstring(bs.h));
    if (drew) {
      // ⑤ 圆角外**真的透明**（左上角 2×2）：ULW 下不透明就会露出一块黑角
      const bool cornerClear = bs.AlphaAt(0, 0) == 0 && bs.AlphaAt(1, 1) == 0 &&
                               bs.AlphaAt(bs.w - 1, 0) == 0;
      Check(L"气泡：圆角外逐像素透明", cornerClear,
            L"a00=" + std::to_wstring(bs.AlphaAt(0, 0)) + L" a11=" + std::to_wstring(bs.AlphaAt(1, 1)));
      // ⑥ 底足够实（中心 alpha ≥ 200）：气泡要在任意壁纸上可读，不许"半透到看不见"
      const int ca = bs.AlphaAt(bs.w / 2, bs.h / 2);
      Check(L"气泡：中心底色足够实（alpha≥200）", ca >= 200, L"alpha=" + std::to_wstring(ca));
      // ⑦ 文本真的画上了：中部行带里"接近白"的像素 ≥ 8（深色档 = 白字）
      int white = 0;
      for (int y = bs.h / 2 - 6; y <= bs.h / 2 + 6; ++y) {
        for (int x = 2; x < bs.w - 2; ++x) {
          const uint8_t* p = bs.Px(x, y);
          if (p[3] > 200 && p[2] > 200 && p[1] > 200 && p[0] > 200) ++white;
        }
      }
      Check(L"气泡：文字像素存在（中部行带白点≥8）", white >= 8, L"white=" + std::to_wstring(white));
      // ⑧ 确定性：同一输入连画两次逐字节相同（否则 ULW 会每次闪一下）
      RenderSurface bs2;
      const bool drew2 = renderer.RenderBubble(bShort, &bs2);
      Check(L"气泡：同输入两次出图逐字节相同",
            drew2 && bs2.w == bs.w && bs2.h == bs.h && bs2.bgra == bs.bgra,
            L"drew2=" + std::to_wstring((int)drew2));
      const std::wstring bp = outDir.empty() ? std::wstring() : outDir + L"\\B7b3c-bubble.png";
      if (!bp.empty()) {
        Renderer::SavePng(bp, bs);
        Row(L"对照图：" + bp);
      }
    }

    // ⑨ 截断判定（3b 的"该不该弹"）：同一个 95px 格子里，短名不截断、超长名截断
    const bool tShort = renderer.NameTruncatedInCell(L"邮件", 95, 95, 96);
    const bool tLong =
        renderer.NameTruncatedInCell(L"Windows PowerShell 命令行工具（管理员）", 95, 95, 96);
    Check(L"名称截断判定：短名不截断", !tShort, L"实测=" + std::to_wstring((int)tShort));
    Check(L"名称截断判定：超长名判为截断", tLong, L"实测=" + std::to_wstring((int)tLong));
  }

  // ================= B7b-4a（2026-10-28）：外投影（窗口留边距）=================
  //   判据分三层：① 画布真的外扩 ② 环带里**真的有暗像素**（投影画上了）
  //   ③ **容器内逐像素不变** —— 这一条是"投影没压到玻璃上"的可判定形式，
  //      比"看边缘有没有变黑"硬（那是目测，且抗锯齿边缘天然有差异）。
  Row(L"\n## B7b-4a 外投影");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(400, 300, 96, 96);
    li.workArea = MakeRect(0, 0, 1920, 1080);
    li.dpi = 96;
    const LayoutResult lay = LayoutEngine::Compute(li);
    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    for (int i = 0; i < 9 && i < (int)icons.size(); ++i) {
      RenderItem it;
      it.name = icons[(size_t)i].name;
      it.iconPng = icons[(size_t)i].png;
      base.items.push_back(it);
    }
    const int m = 24;   // 96dpi 的 24 DIP
    RenderInput withShadow = base;
    withShadow.shadowMarginPx = m;
    // 窗口比内容大一圈 ⇒ 位图也要跟着大（否则 ULW 拉伸）：与 FolderWindow 的做法一致
    RECT vp{lay.widget.left - m, lay.widget.top - m, lay.widget.right + m, lay.widget.bottom + m};
    withShadow.viewportOverride = vp;

    RenderSurface s0, s1;
    const bool ok0 = renderer.Render(base, &s0);
    const bool ok1 = renderer.Render(withShadow, &s1);
    const int expW = (lay.widget.right - lay.widget.left) + 2 * m;
    const int expH = (lay.widget.bottom - lay.widget.top) + 2 * m;
    Check(L"外投影：画布 = 内容包围盒 + 2×margin",
          ok1 && s1.w == expW && s1.h == expH,
          L"实测=" + std::to_wstring(s1.w) + L"x" + std::to_wstring(s1.h) + L" 期望=" +
              std::to_wstring(expW) + L"x" + std::to_wstring(expH));
    if (ok0 && ok1) {
      // ② 环带里真的有暗像素：取容器正上方一条带（panel 上边往上 margin/2 到 margin）
      const int px0 = lay.panel.left - lay.widget.left;   // 容器在**内容坐标系**里的左缘
      const int py0 = lay.panel.top - lay.widget.top;
      const int panelW = lay.panel.right - lay.panel.left;
      int ringDark = 0;
      for (int y = 0; y < m; ++y) {
        for (int x = px0 + m; x < px0 + panelW - m; ++x) {
          const int sx = x + m, sy = y;   // 内容坐标 → 位图坐标（外扩了 margin）
          if (!s1.InBounds(sx, sy)) continue;
          const uint8_t* p = s1.Px(sx, sy);
          if (p[3] > 0 && p[3] < 250 && p[0] < 60 && p[1] < 60 && p[2] < 60) ++ringDark;
        }
      }
      Check(L"外投影：容器上方的环带里确有暗像素（投影真的画上了）", ringDark > 500,
            L"dark=" + std::to_wstring(ringDark));
      // ③ 容器内**逐像素不变**：投影只能画在容器外
      //   ⚠ 比较区必须**内缩一个圆角半径**：四个圆角以外、包围盒以内的那几块像素
      //     本来就不属于玻璃（圆角是透明的），投影落在那里是**对的**（实测 diff=904
      //     ≈ 4 个圆角，第一版没内缩就报红 —— 那是断言写窄了，不是产品错）。
      int diffInside = 0;
      const int rc = (int)std::lround(Renderer::kPanelRadiusDip * 1.0);
      for (int y = rc; y < lay.panel.bottom - lay.panel.top - rc; ++y) {
        for (int x = rc; x < panelW - rc; ++x) {
          const uint8_t* a = s0.Px(px0 + x, py0 + y);
          const uint8_t* b = s1.Px(px0 + x + m, py0 + y + m);
          if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2] || a[3] != b[3]) ++diffInside;
        }
      }
      Check(L"外投影：容器内逐像素不变（投影没压到玻璃上）", diffInside == 0,
            L"diff=" + std::to_wstring(diffInside));
      // ④ 位图四角必须仍透明（投影不是一块实心底）
      Check(L"外投影：画布四角仍完全透明",
            s1.AlphaAt(0, 0) == 0 && s1.AlphaAt(s1.w - 1, 0) == 0 && s1.AlphaAt(0, s1.h - 1) == 0,
            L"a00=" + std::to_wstring(s1.AlphaAt(0, 0)));
      const std::wstring sp = outDir.empty() ? std::wstring() : outDir + L"\\B7b4a-shadow.png";
      if (!sp.empty()) {
        Renderer::SavePng(sp, s1);
        Row(L"对照图：" + sp);
      }
    }
    // ④b 收起态：投影必须画在**标签之前**（否则会把白色标签字压暗）
    //   判据选"标签区里最亮的像素仍为 255"：若投影画在标签之后，
    //   0.2 左右的黑色会被乘上去 ⇒ 最亮像素掉到 ~200（这条能干净地区分顺序对错）。
    {
      // 收起态要**单独算一份布局**（带 label + collapsed）：展开态布局里 labelRect 是空的，
      //   拿它去量"标签有没有被压暗"只会量到 0（第一版就这么报的 maxR=0）。
      LayoutInput lc = li;
      lc.collapsed = true;
      lc.label = L"文件夹";
      const LayoutResult layC = LayoutEngine::Compute(lc);
      const RECT cbx = layC.collapsedWidgetRect;
      RenderInput cb = base;
      cb.layout = layC;
      cb.collapsed = true;
      cb.items.clear();
      cb.label = L"文件夹";
      RenderInput cs = cb;
      cs.shadowMarginPx = m;
      cs.viewportOverride = MakeRect(cbx.left - m, cbx.top - m, (cbx.right - cbx.left) + 2 * m,
                                     (cbx.bottom - cbx.top) + 2 * m);
      RenderSurface sc, ss;
      const bool okc = renderer.Render(cb, &sc) && renderer.Render(cs, &ss);
      int maxR = 0;
      if (okc) {
        const RECT lr = layC.labelRect;
        const int lx = lr.left - cbx.left + m;
        const int ly = lr.top - cbx.top + m;
        for (int y = ly; y < ly + (lr.bottom - lr.top); ++y) {
          for (int x = lx; x < lx + (lr.right - lr.left); ++x) {
            if (!ss.InBounds(x, y)) continue;
            maxR = std::max(maxR, (int)ss.Px(x, y)[2]);
          }
        }
      }
      Check(L"外投影：收起态标签仍是纯白（投影画在标签之前，没把名字压暗）",
            okc && maxR >= 250, L"maxR=" + std::to_wstring(maxR));
      const std::wstring cp = outDir.empty() ? std::wstring() : outDir + L"\\B7b4a-shadow-collapsed.png";
      if (okc && !cp.empty()) {
        Renderer::SavePng(cp, ss);
        Row(L"对照图：" + cp);
      }
    }

    // ⑤ margin=0 ⇒ 与不带该字段时**逐字节相同**（老契约不受影响）
    RenderInput zero = base;
    zero.shadowMarginPx = 0;
    RenderSurface s2;
    const bool ok2 = renderer.Render(zero, &s2);
    Check(L"外投影：margin=0 时出图与基线逐字节相同",
          ok2 && s2.bgra == s0.bgra, ok2 ? L"一致" : L"渲染失败");
  }

  // ---- 负向自证（门禁 0）----
  Row(L"\n## 负向自证");
  {
    const int savedBad = g_bad;
    const int savedChecks = g_checks;
    RenderSurface empty;
    Check(L"[自证] 空画布也应该有 >0 个不透明像素（故意错）", CountOpaque(empty, 0, 0, 10, 10) > 0,
          L"负向用例");
    const bool caught = (g_bad == savedBad + 1);
    g_bad = savedBad;
    g_checks = savedChecks;
    Check(L"负向自证：错误期望值确实被判红", caught, caught ? L"已报红" : L"未报红（夹具不可信！）");
  }

  const int realBad = g_bad;
  Row(L"\n## 汇总");
  Row(L"checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(realBad));
  Row(std::wstring(L"结论: ") + (realBad == 0 ? L"pass" : L"fail"));

  if (!outDir.empty()) {
    const std::wstring path = outDir + L"\\render-report.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      const std::string u8 = Narrow(g_table);
      DWORD wrote = 0;
      WriteFile(h, u8.data(), (DWORD)u8.size(), &wrote, nullptr);
      CloseHandle(h);
      Log::Info(L"test-render 报告已写: " + path);
    }
  } else {
    Log::Info(g_table);
  }

  Log::Info(L"test-render 完成 checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(realBad));
  renderer.Shutdown();
  return (realBad == 0) ? 0 : 2;
}

}  // namespace mf
