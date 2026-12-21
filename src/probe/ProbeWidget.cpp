// MacFolder · probe/ProbeWidget.cpp
// B4 切片 3 探针：`--test-widget=<目录>`
//
// 断言什么（全部**程序内驱动**，不注入键鼠）：
//   ① 收起态窗口矩形 == 挂件格口（B4j：注入 96 步长 ⇒ == 96×96 DIP 缩放后，与旧契约一致）；
//      窗口可见、有内容（UpdateLayeredWindow 成功过）
//   ② 展开态窗口矩形 == 包围盒；D32 起包围盒 == 面板 == `2·M + 3×格步`（探针注入真机格步 95×128
//      ⇒ 本机 325×452 px；未注入格步的老路径仍逐值回退 324×336 DIP）；收起后**回到格口尺寸**
//   ③ 命中表四态：图标块 / 条目格 / 面板空白 / 窗口外（设计-v4 §7.6）
//   ④ 窗口不被搬到 (0,0)（B1 复检 KI-055：pptDst 传 NULL）
//   ⑤ 帧计数在展开/收起后增长、**静止后不再增长**（A3「零重绘」的最小可判定版本）
//   ⑤-b 键盘走**真实消息路径**（前置条件：展开后真有焦点）
//   ⑤-c **缓动曲线正确性**（2026-10-14）：cubic-bezier 语义是"x 处的 y"而非 y(t)；
//        四点独立复算值 + 单调性 + 无过冲 + 对抗性输入，缺一不可（旧实现偏差 0.2658 进度）
//   ⑤-d **降级**：系统「显示动画」关闭 ⇒ 时长归零、直接落终态（UI-v4 §7）
//   ⑤-e **DwmFlush 帧节奏对照**：有/无它两组实测（文档未保证它对 GDI/ULW 有效，故用数据说话）
//   ⑥ 越界翻页被收窄（不越界访问格子）
//   ⑦ B4j 接线：挂件收起态尺寸 == QueryWidgetIconSizePx 的查询值（注入 96 ⇒ 96 DIP；
//      断言"尺寸源 = 格口查询"这一接线本身，防止将来改回硬编码也测不出）
// 退出码：0 = 全过；2 = 有 FAIL。自带负向自证（故意错 → 必须报红）。

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/DxgiCapture.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"

#include "shell/ProcessWatcher.h"
#include "probe/ShotCapture.h"
#include "shell/IconService.h"
#include "ui/DesktopGrid.h"
#include "ui/FolderWindow.h"

namespace mf {
namespace {

probe::Gate g_gate(L"widget");
std::wstring& g_table = g_gate.table;
int& g_checks = g_gate.checks;
int& g_bad = g_gate.bad;
using probe::RectStr;

void Row(const std::wstring& s) { g_gate.Row(s); }

void Check(const wchar_t* name, bool cond, const std::wstring& detail) {
  g_gate.Check(name, cond, detail);
}

// 2026-10-15：std::wstring 重载（断言名常需动态拼接，不必再写 .c_str()）。
void Check(const std::wstring& name, bool cond, const std::wstring& detail) {
  g_gate.Check(name, cond, detail);
}

// ================= D54：把逐帧样本折成"用户看得见的平滑度" =================
// 为什么要专门做这一步（D52 的教训，已写进 known-issues §46 的更正段）：
//   上一轮拿"逐帧进度增量 dprog 在 0.005~0.082（16 倍）之间摆动"当抖动证据 —— 那条**证不了**
//   抖动：弹簧自身就有加速曲线，**即使完美匀速 120Hz 发帧**，dprog 摆幅也有 81×（起点速度≈0）。
//   平均间隔同样不行：均匀 10.4ms 与"8.2/11.8 乱跳"的平均值可以一样。
//
// ⚠⚠ 主判据的口径是本轮**踩了两次坑**才定下来的，两步都留痕：
//   坑①（假判据）：先用 `DwmGetCompositionTimingInfo().cRefresh` 的差值当"上屏保持帧数"。
//      **门禁 0 的反向破坏下它恒为 1、断言全绿** ⇒ 假判据。独立探针查明：cRefresh 是**按需合成**
//      计数、不是 vblank 计数（桌面静止 300ms 只涨 1）。证据 tools/recheck/d54-composition-counter.cpp。
//   坑②（把合法停顿算成抖动）：改用"间隔 > 1.5 个刷新周期"当抖动后，**修好的版本自己也红了**。
//      落盘逐帧 trace 一查就清楚（`DumpPacingTrace` + d54-analyze-traces.py）：
//      那些长间隔**全在画面本来就不动的地方** —— 过冲顶点（progress≈1.0145，速度≈0）与
//      收尾沉降（progress≈1.0000~1.0015，每帧位移 < 0.5px，`AdvanceTo` 按契约"无实质变化不重绘"）。
//      ⇒ "长间隔"本身不是抖动，**"长间隔 ∧ 画面确实在动"**才是。
//   **现在的主判据**：`judderRate` = （间隔 > 1.5×刷新周期 **且** 该间隔内位移 ≥ 可见阈值）的
//      样本占"可见运动样本"的比例。物理含义：画面在明显移动时停发了一帧 ⇒ 上一张被显示
//      ≥2 个刷新周期 ⇒ 用户看到的一次"顿"。
//      修后实测 **0%**；退回 WM_TIMER 节拍实测 **≥8%**（双向数据见 D54-gate-proof-*.log）。
//   副判据（守 D45 那类回归，不判别 D54）：可见运动样本的**间隔中位数 ≤ 1.15×刷新周期**
//      —— 它挡的是"帧率被锁在 60fps / 一唤醒一帧"（那会让中位数变成 2.0×）。
//   诊断量（不判红）：位移比中位/P90（实测它对本轮问题不敏感，因为混着弹簧自身加速曲线）。
struct PacingMetrics {
  int frames = 0;
  double intervalMean = 0.0;
  double intervalMedian = 0.0;
  double intervalP90 = 0.0;
  int moving = 0;        // "可见运动"间隔数（位移 ≥ kVisibleStep）
  int judder = 0;        // 其中间隔 > 1.5×刷新周期的个数（= 判为抖动）
  int pause = 0;         // 长间隔但位移亚像素的个数（= 合法停顿：过冲顶点/收尾沉降）
  double movingMedian = 0.0;   // 可见运动样本的间隔中位数
  double stepMedian = 0.0;
  double stepP90 = 0.0;
};

// "可见位移"阈值（进度单位）：0.0015 ≈ 0.41px @275px 面板。
//   为什么用它来区分"抖动"与"合法停顿"：低于它的位移用户看不见，那一帧不重绘是**契约要求**
//   （静止零重绘），不是缺陷；而≥它的位移在用户眼里是"正在动"，此时停发才是顿。
constexpr double kVisibleStep = 0.0015;

double Quantile(std::vector<double> v, double q) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  int i = (int)(q * (double)(v.size() - 1) + 0.5);
  if (i < 0) i = 0;
  if (i > (int)v.size() - 1) i = (int)v.size() - 1;
  return v[(size_t)i];
}

PacingMetrics EvalPacing(const FolderWindow& w, double vsyncMs) {
  PacingMetrics m;
  m.frames = w.frameSampleCount();
  if (m.frames < 2) return m;
  std::vector<double> ivs, movingIvs, steps;
  double sum = 0.0;
  for (int i = 1; i < m.frames; ++i) {
    const FolderWindow::FrameSample p = w.frameSample(i - 1);
    const FolderWindow::FrameSample c = w.frameSample(i);
    const double iv = c.intervalMs;
    const double d = std::fabs(c.progress - p.progress);
    ivs.push_back(iv);
    steps.push_back(d);
    sum += iv;
    if (d >= kVisibleStep) {
      ++m.moving;
      movingIvs.push_back(iv);
      if (vsyncMs > 0.0 && iv > 1.5 * vsyncMs) ++m.judder;
    } else if (vsyncMs > 0.0 && iv > 1.5 * vsyncMs) {
      ++m.pause;
    }
  }
  m.intervalMean = ivs.empty() ? 0.0 : sum / (double)ivs.size();
  m.intervalMedian = Quantile(ivs, 0.5);
  m.intervalP90 = Quantile(ivs, 0.9);
  m.movingMedian = Quantile(movingIvs, 0.5);
  // 位移比只作诊断：只统计**两侧都可见**的相邻对（亚像素对的比值不是"看得见的抖动"）。
  std::vector<double> ratios;
  for (size_t i = 1; i < steps.size(); ++i) {
    if (steps[i] >= kVisibleStep && steps[i - 1] >= kVisibleStep) {
      ratios.push_back(std::max(steps[i], steps[i - 1]) / std::min(steps[i], steps[i - 1]));
    }
  }
  m.stepMedian = Quantile(ratios, 0.5);
  m.stepP90 = Quantile(ratios, 0.9);
  return m;
}

// 抖动率：可见运动样本里"停发超过 1.5 个刷新周期"的占比；无可见运动样本时返回 -1
double JudderRate(const PacingMetrics& m) {
  if (m.moving <= 0) return -1.0;
  return (double)m.judder / (double)m.moving;
}

std::wstring PacingStr(const PacingMetrics& m) {
  return L"frames=" + std::to_wstring(m.frames) + L" 抖动=" + std::to_wstring(m.judder) + L"/" +
         std::to_wstring(m.moving) + L" 合法停顿=" + std::to_wstring(m.pause) + L" 间隔 均值=" +
         std::to_wstring((int)(m.intervalMean * 100) / 100.0) + L"ms 中位=" +
         std::to_wstring((int)(m.intervalMedian * 100) / 100.0) + L"ms 运动样本中位=" +
         std::to_wstring((int)(m.movingMedian * 100) / 100.0) + L"ms 位移比中位=" +
         std::to_wstring((int)(m.stepMedian * 100) / 100.0) + L" P90=" +
         std::to_wstring((int)(m.stepP90 * 100) / 100.0);
}

// ---- D54：把逐帧样本落盘（供离线分析"长间隔出现在哪一段"）----
// 为什么需要它（实测踩到的混淆）：**动画尾段是亚像素沉降**，`Animator::AdvanceTo` 的
//   "进度无实质变化（<0.0005）⇒ 本帧不重绘"会让那一小段的**间隔天然变长**（15~30ms）——
//   那不是抖动，是"画面本来就没变"。若不把这段分开看，判据会把"合法的尾部跳过"算成"顿"，
//   于是**修好的版本也会红**（本轮第二次门禁 0 的控制组就是被这个混淆打红的，如实留痕）。
//   ⇒ 落盘原始序列，让"长间隔发生在第几帧 / 当时 progress 是多少"可复核，而不是靠推断。
void DumpPacingTrace(const std::wstring& dir, const std::wstring& name, const FolderWindow& w) {
  std::wstring path = dir + L"\\" + name;
  std::wstring s = L"# i  intervalMs  progress  (D54 逐帧样本)\n";
  wchar_t b[128];
  for (int i = 0; i < w.frameSampleCount(); ++i) {
    const FolderWindow::FrameSample f = w.frameSample(i);
    swprintf_s(b, L"%3d  %9.3f  %10.6f\n", i, f.intervalMs, f.progress);
    s += b;
  }
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  if (bytes > 0) {
    std::string u((size_t)bytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u[0], bytes, nullptr, nullptr);
    DWORD wrote = 0;
    WriteFile(h, u.data(), (DWORD)u.size(), &wrote, nullptr);
  }
  CloseHandle(h);
}


}  // namespace

int RunTestWidget(const std::wstring& outDir) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();

  Log::Info(L"test-widget 开始，输出目录: " + outDir);
  g_table += L"# B4 test-widget 判定表（真窗口 + LayoutEngine + Renderer，程序内驱动）\n";

  const std::wstring dir = outDir.empty() ? L"widget-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);

  // 单实例互斥会被本探针触发吗？不会 —— 本探针**不**走 RunApp（不 Acquire 互斥），
  // 直接建窗口。若用户机器上已有 MacFolder 常驻，那是另一回事，日志会写明。
  const HINSTANCE hInst = GetModuleHandleW(nullptr);

  // ---- 建窗：位置刻意放在工作区中部偏左上，确保不触边（避开 clamp 干扰断言）----
  // ⚠ B4j（2026-10-15）：吸附格口注入（SetDesktopGridForTest）。
  // ⚠ B4k（2026-10-15 第二次需求）：块 = 桌面图标**图形**尺寸（注册表 IconSize），
  //   探针注入 **48 DIP 规格**（SetDesktopIconGraphicForTest）——
  //   ⇒ 块 = 48 DIP（120dpi 下 60px），标签默认「文件夹」在块下。
  //   两条注入合起来：格口（吸附基准）/ 块 48（视觉），与真机双真源语义一致。
  //
  // ⚠⚠ 2026-10-15 复检修正（KI-105，夹具失真）：格口注入值原本用 **96 DIP → 120px**，
  //   而**真机格口是 95px**（LVM_GETITEMSPACING min(95,128)）。两者差异使探针**掩盖了
  //   一个真实缺陷**：真机 `lx = 块中心 − 60 = (anchor+47) − 60 = anchor − 13` ⇒
  //   贴左（anchor=0）时标签矩形**被夹到边界**、文字在矩形内居中 ⇒ 相对块右偏；
  //   而探针 120px 格口下 `lx = (anchor+60) − 60 = anchor ≥ 0` ⇒ **夹取永不触发**。
  //   ⇒ 探针格口改为 **76 DIP**（= 95px@120dpi，与真机同口径），让"格口 < 标签带宽"
  //     这一真实几何被覆盖。**夹具必须复现真机几何，否则断言测的是假场景。**
  const UINT dpiProbe = mf::SystemDpi();
  // ⚠⚠ D32（2026-10-15）：注入值由"正方形"改为**真机的两个轴**（95×128）。
  //   为什么必须改（同一族夹具失真，KI-105 的孪生）：
  //     · 旧注入 95×95 让"格距对齐桌面格"这条改动的**纵向那一半完全没被测到** ——
  //       而纵向正是 128≠95 的那一轴，`cellMarginYPx` 与"格高"都只在纵向分叉时才暴露；
  //     · 更直接：真机纵向步长 128 是**含名称行**的，若夹具用 95，断言就永远看不到
  //       "名称行有没有被下一行盖住"这类真实问题。
  //   ⇒ 注入与真机逐值相同的 95×128（76 DIP / 102.4 DIP 经 GridDipToPx 换算）。
  const int kProbeGridPxX = mf::GridDipToPx(76, dpiProbe);    // 76 DIP @120dpi = 95px（真机格口 X）
  const int kProbeGridPxY = mf::GridDipToPx(102, dpiProbe);   // 102 DIP @120dpi ≈ 128px（真机格口 Y）
  mf::SetDesktopGridForTest(kProbeGridPxX, kProbeGridPxY, true);
  mf::SetDesktopIconGraphicForTest(48);
  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  const int wantW = mf::DipToPx(96, mf::SystemDpi());
  int x = work.left + 200;
  int y = work.top + 200;
  if (x + wantW > work.right) x = work.right - wantW - 8;
  if (y + wantW > work.bottom) y = work.bottom - wantW - 8;

  mf::FolderWindow widget;
  if (!widget.Create(hInst, x, y)) {
    Check(L"挂件窗口创建", false, L"Create 返回 false");
    Row(std::wstring(L"结论: fail"));
    return 2;
  }
  Check(L"挂件窗口创建", true, L"hwnd=" + std::to_wstring((uintptr_t)widget.hwnd()));

  // ---- 2026-10-15：探针**默认关掉动画**（确定性静止态），动画行为由专门段落显式打开 ----
  // 为什么必须显式关（此前的隐式依赖是本轮抓出的一个真实夹具缺陷）：
  //   本探针绝大多数段落在验"**静止几何**"（展开态窗口 == 包围盒、命中表、拖动…），
  //   它们都假设 `SetExpanded()` **同步**把窗口落到目标尺寸。
  //   旧实现下"是否播动画"跟随系统 `SPI_GETCLIENTAREAANIMATION`，而**本机该开关为关**
  //   ⇒ 探针长期在"动画关闭"的隐含前提下运行；一旦口径改为"默认自己播"，
  //   `SetExpanded(true)` 后窗口停在**起点**（120×85），这些段落立刻报红：
  //     实测 `展开态窗口 = 包围盒 324x440  实测=120x85 期望=405x550`
  //     ＋ `未命中：窗口外`（layout 已展开、窗口还没长到位，命中判定失配）。
  //   ⇒ 夹具不能依赖"机器恰好把动画关着"。现在**显式**关，动画的默认口径另用
  //     一个全新的 `Animator` 实例断言（见"动画开关"段落），两件事互不干扰。
  widget.animatorForTest().SetAnimationsEnabledForTest(false);

  // ---- 喂真实条目 + 真实图标（与 main.cpp 同源）----
  mf::IconService icons(mf::ConfigStore::DefaultRoot() + L"\\icons");
  const UINT dpi = mf::DpiForWindow(widget.hwnd());
  const int dim = mf::DipToPx(48, dpi) * 2;
  widget.SetIconResolver([&icons, dim](const std::wstring& p) -> std::wstring {
    mf::IconResult r = icons.GetPng(p, dim);
    return r.ok ? r.pngPath : std::wstring();
  });
  std::vector<mf::FolderWindow::Item> items;
  struct Src { const wchar_t* n; const wchar_t* p; };
  const Src srcs[] = {
      {L"记事本", L"C:\\Windows\\System32\\notepad.exe"},
      {L"命令提示符", L"C:\\Windows\\System32\\cmd.exe"},
      {L"字符映射表", L"C:\\Windows\\System32\\charmap.exe"},
      {L"注册表编辑器", L"C:\\Windows\\regedit.exe"},
      {L"Windows 目录", L"C:\\Windows"},
      {L"用户目录", L"C:\\Users"},
      {L"资源管理器", L"C:\\Windows\\explorer.exe"},
      {L"DirectX 诊断", L"C:\\Windows\\System32\\dxdiag.exe"},
      {L"坏条目（不存在）", L"C:\\no\\such\\target.exe"},
  };
  for (const auto& s : srcs) {
    mf::FolderWindow::Item it;
    it.name = s.n;
    it.entryPath = s.p;
    it.missing = (std::wstring(s.p).find(L"\\no\\such\\") != std::wstring::npos);
    items.push_back(it);
  }
  widget.SetItems(std::move(items));
  widget.SetGrid(mf::GridSpec{3, 3});

  // KI-105：探针格口 = 76 DIP(95px)，与真机同口径；D32 起**分轴**（收起居中用的是 X 轴格步，
  //   因为吸附格口 = min(stepX, stepY)，见 DesktopGrid::QueryWidgetIconSizePx）。
  const int px96 = kProbeGridPxX;
  const int pxStepX = kProbeGridPxX;   // 桌面格步（px，横向）——**D33 起只用于吸附，不再决定面板格距**
  const int pxStepY = kProbeGridPxY;   // 桌面格步（px，纵向）
  // D33：面板格边长 = 排版常量 kTileStepDip 落屏值（**不再与桌面网格对齐**，用户 2026-10-16 定稿）
  const int pxStepSq = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kTileStepDip, dpi);
  const int pxTile = mf::DipToPx(92, dpi);
  // ---- B4k：探针期望值（注入口径：格口 96 DIP / 块 48 DIP / 标签默认带）----
  const int pxBlock = mf::DipToPx(48, dpi);                 // 块边长（=桌面图形）
  int blockPxQ = 0; bool blockFromReg = false;
  widget.BlockSizeForTest(&blockPxQ, &blockFromReg);
  // ⚠ D56（KI-176 清零 warning）：原有两个"宽度/高度期望值"局部量（pxLabelW / pxLabelH）
  //   从未被引用（C4189）⇒ 已删除。标签几何的期望值现在只走下面的 ScaleDip 口径那一份，
  //   避免"两处口径各算一遍"（KI-105 同族）。
  const int pxLabelGap = mf::DipToPx(mf::LayoutEngine::kLabelGapDip, dpi);
  // ⚠ D24 实测教训：纵向留白必须用**引擎自己的取整口径** LayoutEngine::ScaleDip，
  //   不能用 mf::DipToPx —— 两者四舍五入实现不同（ScaleDip: floor(x+0.5)；
  //   DipToPx: (x*100+48)/96 整数除），6 DIP@120dpi 分别得 7 与 8，
  //   于是"引擎算 7、探针期望 8"当场 FAIL（这个 FAIL 是正确的：它抓到了口径分叉）。
  const int pxTopPad = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kCollapsedTopPadDip, dpi);
  // 收起态包围盒：**D39 起为正方形**（边长 = 格口/排版量 S）
  //   ⚠ 与 D38 之前的"宽 = max(块, 标签带)、高 = 块 + gap + 标签带"**不同**：
  //     那条公式给 120x85（非方形），而 GrowRect 的等比插值到不了非方形端点 ⇒ 收起末段硬跳。
  //     用户选定「B：收起态做成正方形」⇒ 两端同比、等比插值自动闭合（见 LayoutEngine 的 D39 注释）。
  const int expColW = px96;      // 正方形边长 = 格口 S
  const int expColH = px96;
  // D24：块在格口内**水平居中** ⇒ 左留白 = (格口 − 块)/2
  const int expPadX = (px96 - pxBlock) / 2;

  // ================= ① 收起态 =================
  Row(L"\n## 收起态");
  // ---- B7b-1（2026-10-24）：主题三档接线 ----
  //   只验**产品侧接线**（SetThemeMode → contentDark），像素侧由 `--test-render` 守着。
  //   为什么这条必须在这里：`settings.theme` 从 B6b 起是"写而不读"，
  //   本轮若只改渲染器而漏了 main/窗口这一跳，面板上滑块会动、画面不变（KI-204 同族的"最后一跳")。
  {
    widget.SetThemeMode(L"light");
    const bool lightOk = !widget.contentDark();
    widget.SetThemeMode(L"dark");
    const bool darkOk = widget.contentDark();
    Check(L"B7b-1 SetThemeMode(light) ⇒ 内容用深字", lightOk, L"contentDark=1（应为 0）");
    Check(L"B7b-1 SetThemeMode(dark) ⇒ 内容用白字", darkOk, L"contentDark=0（应为 1）");
    // auto：结果取决于本机系统设置，**不断言方向**（那会让门禁随机器变），只断言"能解析且稳定"
    widget.SetThemeMode(L"auto");
    const bool auto1 = widget.contentDark();
    widget.SetThemeMode(L"auto");
    Check(L"B7b-1 SetThemeMode(auto) 稳定可解析（同一机器两次一致）", auto1 == widget.contentDark(),
          auto1 ? L"本机解析为深色档" : L"本机解析为浅色档");
    widget.SetThemeMode(L"dark");  // 复原产品默认，避免影响后续段落的像素对照
  }
  RECT r0 = widget.rect();
  Check(L"D39 收起态包围盒 = 正方形（边长 = 格口 S）",
        (r0.right - r0.left) == expColW && (r0.bottom - r0.top) == expColH,
        L"实测=" + RectStr(r0) + L" 期望=" + std::to_wstring(expColW) + L"x" +
            std::to_wstring(expColH) + L"（S=" + std::to_wstring(px96) +
            L"；D39 前是 块∪标签 的 120x85，非方形导致等比插值到不了端点）");
  Check(L"块尺寸 = 注入的图形规格（48 DIP）", blockPxQ == pxBlock && blockFromReg,
        L"blockPx=" + std::to_wstring(blockPxQ) + L" 期望=" + std::to_wstring(pxBlock) +
            L" fromRegistry=" + std::to_wstring(blockFromReg ? 1 : 0));
  Check(L"块比吸附格口小（B4k 双真源语义）", blockPxQ < px96,
        L"block=" + std::to_wstring(blockPxQ) + L" grid=" + std::to_wstring(px96));
  // ---- D24（用户实测：「应该吸附在网格中间而不是右上」）----
  //   判据 = 块的**左留白**必须等于 (格口 − 块)/2（水平居中），且纵向留白 = kCollapsedTopPadDip。
  //   实测依据：真实桌面 .lnk 图标在同一格口内左留白 17px = (95−60)/2（见证据目录 B4k-align）。
  //   ⚠ 这条是"防回到贴左上角"的回归断言 —— 首版正是贴左上（左留白 0）被用户当场发现。
  {
    const auto& l0 = widget.layout();
    const POINT a0 = widget.anchorForTest();
    const int gotPadX = l0.icon.left - a0.x;
    const int gotPadY = l0.icon.top - a0.y;
    Check(L"块在格口内水平居中（左留白 = (格口−块)/2）",
          gotPadX == expPadX,
          L"实测左留白=" + std::to_wstring(gotPadX) + L" 期望=" + std::to_wstring(expPadX) +
              L"（格口=" + std::to_wstring(px96) + L" 块=" + std::to_wstring(blockPxQ) +
              L" anchor.x=" + std::to_wstring(a0.x) + L" icon.left=" +
              std::to_wstring(l0.icon.left) + L"）");
    Check(L"块在格口内纵向留白 = kCollapsedTopPadDip（不贴顶也不居中）",
          gotPadY == pxTopPad,
          L"实测上留白=" + std::to_wstring(gotPadY) + L" 期望=" + std::to_wstring(pxTopPad));
    Check(L"块右缘不越出格口（居中后仍整格内）",
          (l0.icon.right - a0.x) <= px96,
          L"块右缘距格左=" + std::to_wstring(l0.icon.right - a0.x) + L" 格口宽=" +
              std::to_wstring(px96));
    // ---- D25（用户实测：「在最左侧会出现这种情况」+「把文字固定位置」）----
    //   标签中心必须**恒定等于块中心**，不得因靠边夹取而偏移。
    //   旧实现把标签矩形夹进工作区，靠边时矩形钉在边界、文字又在矩形内居中
    //   ⇒ 文字相对块右偏（实测最左侧场景偏 13px）。这条断言把"恒定对准"钉死。
    // ---- D39：标签宽度改为**收进正方形包围盒**（否则会被窗口裁掉）----
    //   ⚠ 这条与 D25 的"标签中心 == 块中心"是**同一件事的两种表现**：
    //     D25 要求"不因靠边夹取而偏移"（禁止夹进**工作区**）；D39 则要求标签宽度
    //     不得超过**窗口**（否则硬裁 + 文字缺字）。两者都保住"中心对准"。
    Check(L"D39 标签宽度 = 包围盒宽度（收进窗口，不硬裁）",
          (l0.labelRect.right - l0.labelRect.left) == expColW,
          L"标签宽=" + std::to_wstring(l0.labelRect.right - l0.labelRect.left) + L" 期望=" +
              std::to_wstring(expColW));
    Check(L"标签中心 == 块中心（不因靠边夹取而偏移）",
          // ⚠ D39：容差 1px —— 标签宽 = 格口（本机 95，**奇数**）而块宽 60（偶数），
          //   `left+right` 之和在整数坐标下必然相差 1（中心 237.5 vs 237）。
          //   这是**取整的必然结果**，不是"偏移"；真正的偏移是旧实现的 13px 量级。
          llabs((long long)(l0.labelRect.left + l0.labelRect.right) -
                (long long)(l0.icon.left + l0.icon.right)) <= 1,
          L"标签=(" + std::to_wstring(l0.labelRect.left) + L"," +
              std::to_wstring(l0.labelRect.right) + L") 中心=" +
              std::to_wstring((l0.labelRect.left + l0.labelRect.right) / 2) +
              L" 块中心=" + std::to_wstring((l0.icon.left + l0.icon.right) / 2));
  }
  Check(L"窗口未被搬到 (0,0)（KI-055 回归）", !(r0.left == 0 && r0.top == 0),
        L"位置=(" + std::to_wstring(r0.left) + L"," + std::to_wstring(r0.top) + L")");
  Check(L"窗口可见", IsWindowVisible(widget.hwnd()) != FALSE, L"");
  const long long f0 = widget.frameCount();
  Check(L"首绘已发生（帧计数 > 0）", f0 > 0, L"frames=" + std::to_wstring(f0));

  // ================= ①-b 收起态窗口必须停在锚点（用户实测"卡死"的那个 bug） =================
  {
    // ⚠ 这条来自真实事故：`RelayoutAndRedraw` 里 SetWindowPos 误用了**局部** `lay.widget`
    //   （收起态已把**成员** layout_.widget 覆盖成图标矩形）⇒ 收起态窗口被放到**面板**的位置，
    //   日志实证 win=(1515,…) 而 anchor=(1800,…)，差 285px；用户看到"图标在 A、窗口在 B"，
    //   拖动时视觉上图标不动，表现得像"卡死、无法继续右移"。
    // B4k：标签居中会把包围盒向左扩（标签 96 DIP > 块 48 DIP 时 win.left == label.left），
    //   判据从"窗口==块"改为"窗口矩形 == 布局包围盒"（两者一致 ⇒ 渲染原点与窗口重合）。
    const RECT rr = widget.rect();
    const auto& ll = widget.layout();
    Check(L"收起态窗口 == 布局包围盒（渲染原点一致）",
          rr.left == ll.widget.left && rr.top == ll.widget.top &&
              (rr.right - rr.left) == (ll.widget.right - ll.widget.left) &&
              (rr.bottom - rr.top) == (ll.widget.bottom - ll.widget.top),
          L"win=" + RectStr(rr) + L" widget=" + RectStr(ll.widget));
    // ⚠ D24：块在包围盒内**水平居中**
    //   ⚠ D39：包围盒改为正方形后，**顶边不再等于块顶** —— 块与标签整体在正方形内
    //     垂直居中（内容高 85 == 边长 85 时恰好相等，但公式必须按"居中"写，
    //     否则一旦 S 或内容高变化，这条断言就会绑死一个巧合）。
    Check(L"块矩形在窗口内水平居中（D24）",
          ll.icon.left == ll.widget.left + (ll.widget.right - ll.widget.left - pxBlock) / 2,
          L"icon=" + RectStr(ll.icon) + L" widget=" + RectStr(ll.widget));
    // D39：块+标签整体在正方形内垂直居中 ⇒ 上留白 == 下留白（内容高与边长相等时为 0）
    {
      const int contentTop = ll.icon.top;
      const int contentBot = ll.labelRect.bottom > ll.icon.bottom ? ll.labelRect.bottom
                                                                 : ll.icon.bottom;
      const int up = contentTop - ll.widget.top;
      const int down = ll.widget.bottom - contentBot;
      const int dlt = (up > down) ? (up - down) : (down - up);
      Check(L"D39 收起态内容在正方形包围盒内垂直居中（上下留白差 ≤1px）", dlt <= 1,
            L"上=" + std::to_wstring(up) + L" 下=" + std::to_wstring(down) + L" 差=" +
                std::to_wstring(dlt));
    }
    RECT wk = mf::WorkAreaForPoint(POINT{0, 0});
    Check(L"收起态窗口整体在工作区内",
          rr.left >= wk.left && rr.top >= wk.top && rr.right <= wk.right && rr.bottom <= wk.bottom,
          L"win=" + RectStr(rr) + L" work=" + RectStr(wk));
  }

  // ================= ② 展开态 =================
  Row(L"\n## 展开态");
  {
    // 同纪律：先执行副作用，再断言
    const bool ch = widget.SetExpanded(true);
    const bool isExp = widget.expanded();
    Check(L"SetExpanded(true) 生效", ch && isExp,
          std::wstring(L"changed=") + (ch ? L"1" : L"0"));
    // D74（2026-10-25 用户要求）：任何截图/录屏都必须能看到挂件。
    DWORD aff = 0;
    const bool got = GetWindowDisplayAffinity(widget.hwnd(), &aff) != FALSE;
    Check(L"D74 挂件可被截图（WDA_NONE）", got && aff == WDA_NONE,
          L"aff=" + std::to_wstring(aff));
  }
  // ---- B7b-2（2026-10-24）：悬停接线（鼠标消息 → 命中表 → 渲染输入）----
  //   像素断言（`--test-render`）只能证明"给了 hoverIndex 会画高光"，
  //   证明不了"鼠标移上去 hoverIndex 会被填" —— 这里补上后三跳。
  {
    const auto& L = widget.layout();
    const RECT rr = widget.rect();
    const RECT c1 = L.cells[1];
    POINT inCell{(c1.left + c1.right) / 2 - rr.left, (c1.top + c1.bottom) / 2 - rr.top};
    widget.HoverAtForTest(inCell);
    const int h1 = widget.hoverIndexForTest();
    // 面板左上角的内边距里（不在任何格子上）⇒ 必须清成 -1
    POINT margin{L.panel.left + 3 - rr.left, L.panel.top + 3 - rr.top};
    widget.HoverAtForTest(margin);
    const int h2 = widget.hoverIndexForTest();
    Check(L"B7b-2 鼠标移到条目格上 ⇒ hoverIndex 指向该格", h1 == 1,
          L"hover=" + std::to_wstring(h1));
    Check(L"B7b-2 鼠标移到面板留白处 ⇒ hoverIndex 清空", h2 == -1,
          L"hover=" + std::to_wstring(h2));
  }
  // ---- B7b-3（F7 / D19）：运行中指示点 ----
  //   分两层验：① 判定口径（纯函数，不依赖机器上真的在跑什么）；
  //   ② 接线（快照 → RenderItem.running → 轮询生命周期）。
  //   ⚠ 全部用**显式快照**喂进来，不依赖本机进程表 —— 否则门禁结果随"此刻开了什么程序"漂移。
  {
    // ① 口径：exe 按文件名（大小写不敏感）；文档 / URL / 无扩展名 ⇒ 不跟踪
    const std::wstring kExePath = L"C:/Windows/System32/Notepad.EXE";
    Check(L"F7 口径：.exe 取文件名（小写）",
          mf::ProcessWatcher::TrackableExeName(kExePath) == L"notepad.exe",
          mf::ProcessWatcher::TrackableExeName(kExePath));
    Check(L"F7 口径：文档不跟踪", mf::ProcessWatcher::TrackableExeName(L"C:/a/b.txt").empty(),
          L"");
    Check(L"F7 口径：URL 不跟踪",
          mf::ProcessWatcher::TrackableExeName(L"https://example.com/x").empty(), L"");
    Check(L"F7 口径：文件夹不跟踪",
          mf::ProcessWatcher::TrackableExeName(L"C:/Windows").empty(), L"");
    Check(L"F7 匹配：大小写不敏感且空名恒 false",
          mf::ProcessWatcher::IsRunning(L"CMD.EXE", {L"cmd.exe", L"explorer.exe"}) &&
              !mf::ProcessWatcher::IsRunning(L"", {L"cmd.exe"}),
          L"");

    // ② 接线：探针条目里 cmd.exe / notepad.exe 都是"跟踪目标"（文档类条目不存在，属负向）
    widget.SetRunningSet({L"cmd.exe"});
    const int runningCmd = widget.runningCountForTest();
    widget.SetRunningSet({});
    const int runningNone = widget.runningCountForTest();
    Check(L"F7 接线：快照含 cmd.exe ⇒ 恰好 1 个条目点亮", runningCmd == 1,
          L"n=" + std::to_wstring(runningCmd));
    Check(L"F7 接线：空快照 ⇒ 无指示点", runningNone == 0, L"n=" + std::to_wstring(runningNone));

    // ③ 生命周期：展开时轮询开、收起即停（UI-v8 §11.2「静止停止」）
    const bool pollingExpanded = widget.processPollingForTest();
    widget.SetExpanded(false);
    const bool stopped = !widget.processPollingForTest();
    widget.SetExpanded(true);            // 复原，后续段落仍在展开态
    const bool pollingAgain = widget.processPollingForTest();
    Check(L"F7 生命周期：展开态在轮询", pollingExpanded, L"");
    Check(L"F7 生命周期：收起后轮询停止", stopped, L"");
    Check(L"F7 生命周期：再次展开恢复轮询", pollingAgain, L"");
  }

  RECT r1 = widget.rect();
  // ---- 2026-10-15：本断言原先把 Down 方向的 324x440 写死 ⇒ 默认方向一改就假红（实测 535x420）。
  //   改为**两条方向无关 / 方向感知**的判据，既更严格也不再绑死某个默认值：
  //     ① 窗口尺寸 == layout.widget 尺寸（**与方向无关**，且正是"渲染原点一致"的前提）；
  //     ② 窗口尺寸 == UI-v3 §6 公式按**当前方向**算出的值（方向感知，覆盖契约本身）。
  {
    const auto& l0 = widget.layout();
    // ⚠ D56（KI-176）：原名 wantW/wantH 与外层同名（C4456 遮蔽）⇒ 改名 boxW/boxH。
    const int boxW = l0.widget.right - l0.widget.left;
    const int boxH = l0.widget.bottom - l0.widget.top;
    Check(L"展开态窗口尺寸 == 并集包围盒尺寸（与展开方向无关）",
          (r1.right - r1.left) == boxW && (r1.bottom - r1.top) == boxH,
          L"实测=" + RectStr(r1) + L" widget=" + RectStr(l0.widget));
  }
  {
    // ---- D32（用户 2026-10-15「让大框和小框一样是正方形的」）：展开态尺寸 = 面板尺寸 ----
    //   为什么期望值在这里**手写算式**而不是调 PanelWidthPx()：若夹具调用被测函数算期望，
    //   那条断言就是同义反复（函数改了、期望跟着改，永远绿）。这里按契约独立算一遍：
    //     S = min(注入的桌面格步两轴)          —— 方形口径（大框、小框、格子都是正方形）
    //     M = max(16 DIP→px(截断), ⌈(S − 图形)/2⌉)
    //     面板宽 = 面板高 = 2M + 3S
    // v9 定稿：M = max(kPadMinDip, ⌈(S−内容块高)/2⌉) = **格内居中偏移**（两者相等 ⇒ 四边留白相等）
    // D36（2026-10-16）：参考量由"图形"改为"**内容块**（图标 + 间隙 + 一行名称）"。
    //   ⚠ 这里同样**独立手写算式**、不调被测函数，保持这条断言的可反证性。
    const int d36Gap = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kContentNameGapDip, dpi);
    const int d36Line = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kContentNameLineDip, dpi);
    const int d36Content = pxBlock + d36Gap + d36Line;
    const int d36Ref = (d36Content < pxStepSq) ? d36Content : pxStepSq;
    const int need = (pxStepSq - d36Ref + 1) / 2;
    int expM = need;
    const int minPad = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kPadMinDip, dpi);
    if (expM < minPad) expM = minPad;
    const int fW = 2 * expM + 3 * pxStepSq;
    const int fH = fW;   // 方形：两轴同一份 M 与同一个 S
    Check(L"展开态窗口尺寸 == 面板尺寸（D32 方形口径：2×留白 + 3×格边长，面板为正方形）",
          (r1.right - r1.left) == fW && (r1.bottom - r1.top) == fH,
          L"实测=" + RectStr(r1) + L" 期望=" + std::to_wstring(fW) + L"x" + std::to_wstring(fH) +
              L"（注入桌面格步=" + std::to_wstring(pxStepX) + L"x" + std::to_wstring(pxStepY) +
              L" → 方形格边长=" + std::to_wstring(pxStepSq) + L" 留白=" + std::to_wstring(expM) + L"）");
  }
  // ⚠ 窗口位置必须**等于并集包围盒**（不是锚点）：渲染器的画面原点就是 layout.widget，
  //   二者不一致会导致整张图平移 —— 用户截图实证的"向上翻转后面板只剩一行可见"就是这个。
  {
    const auto& l0 = widget.layout();
    Check(L"窗口位置 == 并集包围盒（画面原点一致）",
          r1.left == l0.widget.left && r1.top == l0.widget.top,
          L"win=(" + std::to_wstring(r1.left) + L"," + std::to_wstring(r1.top) + L") widget=(" +
              std::to_wstring(l0.widget.left) + L"," + std::to_wstring(l0.widget.top) + L")");
    Check(L"图标在窗口内（锚点未被平移）",
          l0.icon.left >= l0.widget.left && l0.icon.top >= l0.widget.top &&
              l0.icon.right <= l0.widget.right && l0.icon.bottom <= l0.widget.bottom,
          L"icon=" + RectStr(l0.icon) + L" widget=" + RectStr(l0.widget));
  }
  // B4k：锚点语义 = 吸附格（anchorForTest）；展开/收起都不得移动锚点。
  //   （旧断言用 win.left == icon.left —— 标签外扩后不成立，改为与锚点记录比对。）
  {
    const POINT aExp = widget.anchorForTest();
    Check(L"展开态锚点未动（吸附格左上角不变）",
          widget.layout().icon.left == aExp.x && widget.layout().icon.top == aExp.y,
          L"锚点=(" + std::to_wstring(aExp.x) + L"," + std::to_wstring(aExp.y) +
              L") 展开 icon=(" + std::to_wstring(widget.layout().icon.left) + L"," +
              std::to_wstring(widget.layout().icon.top) + L")");
  }
  Check(L"layout.perPage = 9", widget.layout().perPage == 9, L"perPage=" + std::to_wstring(widget.layout().perPage));
  Check(L"layout.itemsOnPage = 9", widget.layout().itemsOnPage == 9,
        L"itemsOnPage=" + std::to_wstring(widget.layout().itemsOnPage));
  // ---- D32：**接线断言 + 方形不变量**（本轮的判据核心）----
  //   为什么必须有这一条：上面"尺寸 == 2M + 3×S"验的是**公式**，而这次的失败模式是
  //   "格步根本没接进 LayoutInput"（引擎收到 0 → 走回退 → 面板仍是 324×336，而上面那条
  //   只要期望也算成回退值就会**照样绿**）。⇒ 这里直接量"被测量的本身"：
  //     ① 面板格距（cells 的相邻间距）**逐像素等于**格边长；
  //     ② 且它**不等于**旧契约的 100 DIP pitch（否则说明还在走回退）；
  //     ③ **方形不变量**：横向节距 == 纵向节距、左右留白 == 上下留白、面板宽 == 面板高
  //        （用户 2026-10-15「让大框和小框一样是正方形的」）。
  //   输入取 TileStepForTest()（与产品同路径），不清缓存、不重新查询 —— 照 KI-102。
  {
    const auto& L = widget.layout();
    // D33：面板格边长不再来自桌面格步 ⇒ 这里取**引擎实际用的排版量**（与产品同一常量），
    //   而不再读 TileStepForTest（那是"桌面格步"，现在只服务吸附）。
    const int s = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kTileStepDip, dpi);
    const int pitchX = (L.cellCount >= 2) ? (int)(L.cells[1].left - L.cells[0].left) : -1;
    const int pitchY = (L.cellCount >= 4) ? (int)(L.cells[3].top - L.cells[0].top) : -1;
    const int oldPitch = mf::DipToPx(mf::LayoutEngine::kTileDip + mf::LayoutEngine::kGapDip, dpi);
    Check(L"面板格距 == 格边长（横向，逐像素）", s > 0 && pitchX == s,
          L"pitchX=" + std::to_wstring(pitchX) + L" 格边长=" + std::to_wstring(s));
    // ⚠ 方形口径：探针注入的是**非方形**桌面格步（95×128 = 真机同值）⇒ 引擎必须取 min 得 95，
    //   故纵向节距也必须是 95（**不是** 128）。这条正是"忘了取 min"的判别点。
    Check(L"面板格距 == 格边长（纵向，逐像素；D33 方形 ⇒ 两轴同一个排版量）", s > 0 && pitchY == s,
          L"pitchY=" + std::to_wstring(pitchY) + L" 格边长=" + std::to_wstring(s));
    // D33：格距由排版常量决定 ⇒ 与"旧契约 pitch"不再是契约关系，故不断言两者不等；
    //   改为断言"格距 == kTileStepDip 落屏值"（上方两条已覆盖），这里只报数值备查。
    Row(L"     旧契约 pitch（仅备查，D33 起无契约关系）=" + std::to_wstring(oldPitch));
    Check(L"格子是正方形（横向节距 == 纵向节距）", pitchX > 0 && pitchX == pitchY,
          L"pitchX=" + std::to_wstring(pitchX) + L" pitchY=" + std::to_wstring(pitchY));
    Check(L"格子本身是正方形（格宽 == 格高）",
          (L.cells[0].right - L.cells[0].left) == (L.cells[0].bottom - L.cells[0].top),
          L"cell0=" + RectStr(L.cells[0]));
    // 格子带在面板内居中（同一份 M ⇒ 左右/上下留白各自相等）
    const RECT p = L.panel;
    const int leftGap = L.cells[0].left - p.left;
    const int rightGap = p.right - L.cells[2].right;
    const int colTop = L.cells[0].top - p.top;
    const int colBot = p.bottom - L.cells[6].bottom;
    Check(L"格子带在面板内居中（左右留白相等）", leftGap == rightGap,
          L"左=" + std::to_wstring(leftGap) + L" 右=" + std::to_wstring(rightGap));
    Check(L"格子带在面板内居中（上下留白相等）", colTop == colBot,
          L"上=" + std::to_wstring(colTop) + L" 下=" + std::to_wstring(colBot));
    Check(L"四边留白两轴相等（上下 == 左右；用户「保持上下和左右距离相等」）",
          L.cellMarginPx == L.cellMarginYPx && leftGap == colTop,
          L"Mx=" + std::to_wstring(L.cellMarginPx) + L" My=" + std::to_wstring(L.cellMarginYPx) +
              L" 左留白=" + std::to_wstring(leftGap) + L" 上留白=" + std::to_wstring(colTop));
    Check(L"面板是正方形（大框：面板宽 == 面板高；用户「让大框…是正方形的」）",
          (p.right - p.left) == (p.bottom - p.top),
          L"panel=" + RectStr(p));
    // D36 口径（2026-10-16 用户：「优化缩放过程中出现的不等距问题」）：
    //   M = max(kPadMinDip, ⌈(S − **内容块高**)/2⌉)，其中内容块高 = 图标 + 间隙 + 一行名称。
    //   ⚠ 参考量从"图形"换成"内容块"：展开态的格子里装的是"图标 + 名称"，只按图标推 M
    //     会让内容包络到面板边的**上下**距离与左右不等（实测上 25 / 下 21）。
    {
      const int gapPx = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kContentNameGapDip, dpi);
      const int linePx = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kContentNameLineDip, dpi);
      const int contentH = pxBlock + gapPx + linePx;
      const int ref = (contentH < s) ? contentH : s;
      int expMv = (s - ref + 1) / 2;          // = 格内居中偏移 = 边距
      const int minV = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kPadMinDip, dpi);
      if (expMv < minV) expMv = minV;
      Check(L"格边距 == max(kPadMinDip, ⌈(格边长−内容块高)/2⌉)（D36：边距 == 内容居中偏移）",
            L.cellMarginPx == expMv,
            L"实报 M=" + std::to_wstring(L.cellMarginPx) + L" 期望=" + std::to_wstring(expMv) +
                L" S=" + std::to_wstring(s) + L" 内容块高=" + std::to_wstring(contentH) +
                L"(图标=" + std::to_wstring(pxBlock) + L"+间隙=" + std::to_wstring(gapPx) +
                L"+名称=" + std::to_wstring(linePx) + L")");
      Check(L"格内图标偏移 == 格边距（同一份 M ⇒ 图标可贴面板边）",
            L.cellOffsetPx == L.cellMarginPx,
            L"offset=" + std::to_wstring(L.cellOffsetPx) + L" M=" + std::to_wstring(L.cellMarginPx));
    }
    // ---- D36 主判据：展开态"内容包络 → 面板边"四边留白相等 ----
    //   为什么单列这一条：用户报的就是"不等距"，而此前**没有任何断言**守护它
    //   （旧断言只验"格内偏移 == M"，但 M 与"内容包络到面板边"在旧口径下根本不是一回事）。
    //   判据**与绘制同源**：调 Renderer 导出的一组函数，不在这里重写算式
    //   （照 KI-102 教训：夹具自己推一遍 ⇒ 同义反复的假绿）。
    {
      const float sc = (float)dpi / 96.0f;
      const float cellHpx = (float)s;   // 方形口径：格高 == 格边长
      const float top = mf::Renderer::ExpandedInsetTopPx(L.cellMarginPx, cellHpx, sc);
      const float bot = mf::Renderer::ExpandedInsetBottomPx(L.cellMarginPx, cellHpx, sc);
      const int dTB = (int)(top - bot);
      Check(L"D36 展开态内容上下留白相等（内容包络在面板内垂直居中）", dTB == 0,
            L"上留白=" + std::to_wstring((int)top) + L" 下留白=" + std::to_wstring((int)bot) +
                L" 差=" + std::to_wstring(dTB) + L" (格高=" + std::to_wstring((int)cellHpx) +
                L" 内容块高=" +
                std::to_wstring((int)mf::Renderer::ContentBlockHeightPx(sc)) + L")");
      // 左右留白：内容包络的左缘由"首列图标左缘"、右缘由"末列图标右缘"决定；
      //   两者都由同一个 M 与同一个格内偏移推出 ⇒ 恒等。这里断言的是**接线**：
      //   格内横向偏移必须等于面板边距（否则左右就不等，实测过 左20/右40 的历史故障）。
      Check(L"D36 展开态内容左右留白相等（格内横向偏移 == 面板边距）",
            L.cellOffsetPx == L.cellMarginPx,
            L"图标左留白=" + std::to_wstring(L.cellOffsetPx) + L" M=" +
                std::to_wstring(L.cellMarginPx));
    }
    Row(L"     格距接线：注入桌面格步=" + std::to_wstring(pxStepX) + L"x" + std::to_wstring(pxStepY) +
        L" → 方形格边长=" + std::to_wstring(s) + L" 面板格距=" + std::to_wstring(pitchX) + L"x" +
        std::to_wstring(pitchY) + L" 四边留白=" + std::to_wstring(L.cellMarginPx));
    // TEMP-DIAG（内边距收紧期临时）：把引擎那两个函数的**原始返回**打出来，定位"为什么 M 不降"。
    {
      int m1 = -1, m2 = -1;
      const int w1 = mf::LayoutEngine::PanelWidthPx(3, 95, pxBlock, dpi, &m1);
      const int h1 = mf::LayoutEngine::PanelHeightPx(3, 95, pxBlock, dpi, &m2);
      const int minPx = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kPadMinDip, dpi);
      const int padPx2 = (int)((double)mf::LayoutEngine::kPadDip * (double)dpi / 96.0);
      Row(L"     诊断kPad: kPadDip=" + std::to_wstring(mf::LayoutEngine::kPadDip) +
          L" kPadMinDip=" + std::to_wstring(mf::LayoutEngine::kPadMinDip) +
          L" → padPx(截断)=" + std::to_wstring(padPx2) + L" minPadPx=" + std::to_wstring(minPx) +
          L" | PanelWidthPx(3,95,g,120)=" + std::to_wstring(w1) + L" M=" + std::to_wstring(m1) +
          L" | PanelHeightPx=" + std::to_wstring(h1) + L" M=" + std::to_wstring(m2) +
          L" | need=⌈(95−" + std::to_wstring(pxBlock) + L")/2⌉=" +
          std::to_wstring((95 - pxBlock + 1) / 2));
    }
  }
  // ================= ③ 命中表四态 =================
  Row(L"\n## 命中表（设计-v4 §7.6）");
  const RECT icon = widget.layout().icon;
  const RECT cell0 = widget.layout().cells[0];
  POINT pIcon{icon.left + 4, icon.top + 4};
  POINT pCell{cell0.left + 8, cell0.top + 8};
  POINT pCellMid{cell0.left + pxTile / 2, cell0.top + pxTile / 2};
  // 面板空白：现在按**用户口径**取点 —— 面板矩形的四个角内侧（"内部"= 完整矩形，圆角不参与）。
  // ⚠ KI-187（2026-10-18）教训：这里曾连续 10 次改"哪个坐标算留白"，全都白费。
  //   根因不在坐标，而在**产品判据被写成了圆角形状**；用户口径是"内部任何地方都不收起"，
  //   判据回到矩形之后，这个点自然就是"面板内空白"（连角上那点都算内部）。
  //   ⇒ 以后改这里，先确认产品的"内部"定义，不要靠调坐标去凑判定表。
  POINT pGap{};
  {
    const RECT gl = widget.GlassRect();
    pGap = POINT{gl.left + 2, gl.top + 2};   // 面板左上角内侧：矩形内、不在任何条目格里
  }
  POINT pOutside{widget.rect().right + 200, widget.rect().bottom + 200};

  // ⚠ 断言写法纪律：**先把副作用执行掉、再算布尔**。
  //   初版写 `HitTestPart(p,&idx) == Cell && idx == 0` —— `idx == 0` 与副作用调用之间的
  //   求值顺序在 C++ 里**未定义**（实测首次运行就打出 "idx=-1" 这种自相矛盾的日志）。
  int idx = -1;
  {
    // ⚠ KI-187（2026-10-18）：展开态**不再把 icon 当命中** —— 面板以块中心为中心把它整个盖住，
    //   点那里必须算"内部"⇒ 不收起（用户口径）。所以"点块 = IconTile"只能在**收起态**判；
    //   展开态点同一位置的行为由「KI-187 ②」专条守护。
    const bool wasExpanded = widget.expanded();
    if (wasExpanded) {
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }
    const RECT iconC = widget.layout().icon;
    const POINT pIconC{iconC.left + 4, iconC.top + 4};
    const mf::FolderWindow::HitPart hpc = widget.HitTestPart(pIconC, &idx);
    Check(L"命中：图标块（收起态）", hpc == mf::FolderWindow::HitPart::IconTile,
          L"点=(" + std::to_wstring(pIconC.x) + L"," + std::to_wstring(pIconC.y) + L") 命中=" +
              std::to_wstring((int)hpc));
    if (wasExpanded) {
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pCell, &idx);
    Check(L"命中：条目格（格内左上）", hp == mf::FolderWindow::HitPart::Cell && idx == 0,
          L"idx=" + std::to_wstring(idx));
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pCellMid, &idx);
    Check(L"命中：条目格（格中心，图标区也归格）",
          hp == mf::FolderWindow::HitPart::Cell && idx == 0, L"idx=" + std::to_wstring(idx));
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pGap, &idx);
    // 按用户口径：**面板矩形内任何位置都算"内部"**，包括四个角（圆角不参与命中）。
    Check(L"命中：面板空白（面板内、不在任何条目格上）", hp == mf::FolderWindow::HitPart::Panel,
          L"点=(" + std::to_wstring(pGap.x) + L"," + std::to_wstring(pGap.y) + L")" +
              L" 面板=" + RectStr(widget.layout().panel) + L" 命中格号=" + std::to_wstring(idx) +
              L"（-1 = 不在任何格内） 展开=" + std::wstring(widget.expanded() ? L"1" : L"0"));
    // ---- 关于"点原图标位置"为什么不在这里断言 ----
    //   展开态格子几乎铺满面板（实测中心行 `..CCC…IIIII…CCC.`），**收起态块中心投影进展开面板
    //   之后仍落在某个条目格里**（本轮三次取点分别命中 Cell）—— 点条目格 → 启动条目，这是正确行为。
    //   ⇒ 「点原图标位置不收起」这条**行为**由下面「KI-187 ②」用真实一击守护（已绿）；
    //     这里不再写一条"期望 Panel"的断言 —— 那会是一条永远红的假断言（门禁 0 的反面）。
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pOutside);
    Check(L"未命中：窗口外", hp == mf::FolderWindow::HitPart::None, L"");
  }
  {
    // 收起态：图标块之外的区域不应再命中 Cell/Panel
    const bool collapsed = widget.SetExpanded(false);
    // ⚠ D24：pIcon 是在**展开态**下算的（那时 icon==anchor=格口左上）；收起态块已右移居中
    //   ⇒ 必须用**当前收起态布局**重算块内点，否则点在块外，断言测的不是"命中块"。
    const RECT iconNow = widget.layout().icon;
    const POINT pIconNow{iconNow.left + 4, iconNow.top + 4};
    const mf::FolderWindow::HitPart a = widget.HitTestPart(pIconNow);
    const mf::FolderWindow::HitPart b = widget.HitTestPart(pCell);
    Check(L"收起态：同一屏幕点只命中图标块",
          collapsed && a == mf::FolderWindow::HitPart::IconTile &&
              b == mf::FolderWindow::HitPart::None,
          L"块内点=(" + std::to_wstring(pIconNow.x) + L"," + std::to_wstring(pIconNow.y) +
              L") icon=" + RectStr(iconNow));
  }

  // ================= ④ 收起回包围盒 =================
  Row(L"\n## 收起回退");
  RECT r2 = widget.rect();
  Check(L"D39 收起态窗口回正方形包围盒",
        (r2.right - r2.left) == expColW && (r2.bottom - r2.top) == expColH,
        L"实测=" + RectStr(r2) + L" 期望=" + std::to_wstring(expColW) + L"x" +
            std::to_wstring(expColH));
  Check(L"收起态锚点与初始一致（可持久化）", r2.left == r0.left && r2.top == r0.top,
        L"实测=(" + std::to_wstring(r2.left) + L"," + std::to_wstring(r2.top) + L")");

  // ================= ④-b B4j 接线：吸附格口尺寸源 = 桌面格口查询 =================
  // 注入 96 步长 ⇒ 查询值必为 96 DIP 缩放后。B4k 起格口只做**吸附基准**（不再是块尺寸），
  //   本段断言"吸附格 == 格口查询值"（CollapsedSizeForTest 语义相应收窄）。
  Row(L"\n## B4j 吸附格口尺寸源（桌面格口接线）");
  {
    int wantPx = 0; bool wantShell = false;
    mf::QueryWidgetIconSizePx(dpi, &wantPx, &wantShell);
    int gotPx = 0; bool gotShell = false;
    widget.CollapsedSizeForTest(&gotPx, &gotShell);
    Check(L"查询值有效（96 注入 → 96 DIP 缩放后）", wantShell && wantPx == px96,
          L"wantPx=" + std::to_wstring(wantPx) + L" fromShell=" + (wantShell ? L"1" : L"0"));
    Check(L"吸附格口 == 格口查询值（接线已接上）", gotPx == wantPx,
          L"collapsedPx=" + std::to_wstring(gotPx) + L" wantPx=" + std::to_wstring(wantPx));
    Check(L"尺寸来源标记 fromShell=1（不是回退常量巧合）", gotShell,
          L"collapsedFromShell=" + std::to_wstring(gotShell ? 1 : 0));
  }

  // ================= ④-c B4k 接线：块尺寸源 = 桌面图标图形（注册表） =================
  Row(L"\n## B4k 块尺寸源（桌面图标图形接线）");
  {
    int wantPx = 0; bool wantReg = false;
    mf::QueryDesktopIconGraphicSizePx(dpi, &wantPx, &wantReg);
    int gotPx = 0; bool gotReg = false;
    widget.BlockSizeForTest(&gotPx, &gotReg);
    Check(L"图形查询值有效（48 注入 → 48 DIP 缩放后）", wantReg && wantPx == pxBlock,
          L"wantPx=" + std::to_wstring(wantPx) + L" fromRegistry=" +
              std::to_wstring(wantReg ? 1 : 0));
    Check(L"块尺寸 == 图形查询值（接线已接上）", gotPx == wantPx,
          L"blockPx=" + std::to_wstring(gotPx) + L" wantPx=" + std::to_wstring(wantPx));
    const auto& lay = widget.layout();
    Check(L"标签矩形在块正下方（gap=4 DIP），宽度收进正方形包围盒（D39）",
          lay.hasLabel && lay.labelRect.top == lay.icon.bottom + pxLabelGap &&
              (lay.labelRect.right - lay.labelRect.left) == expColW,
          L"label=" + RectStr(lay.labelRect) + L" icon.bottom=" +
              std::to_wstring(lay.icon.bottom) + L" gap=" + std::to_wstring(pxLabelGap));
  }

  // ================= ④-d B4k：SetLabel 更新标签（含清空 = 无标签）=================
  Row(L"\n## B4k 标签更新（SetLabel）");
  {
    widget.SetLabel(L"测试名ABC");
    RECT ra = widget.rect();
    Check(L"D39 SetLabel 后包围盒仍为正方形（宽度不随标签变化）", (ra.right - ra.left) == expColW,
          L"win=" + RectStr(ra));
    widget.SetLabel(L"");
    RECT rb = widget.rect();
    // ⚠ D39：**无标签时包围盒也保持正方形**（不再退化为块尺寸的 60 方块）——
    //   否则"有/无标签"两端形状不同，收起动画又会遇到"到不了端点"的同类问题。
    Check(L"D39 清空标签后收起包围盒仍 = 正方形（不塌回块尺寸）",
          (rb.right - rb.left) == expColW && (rb.bottom - rb.top) == expColH,
          L"win=" + RectStr(rb) + L" 期望=" + std::to_wstring(expColW) + L" 正方形");
    widget.SetLabel(L"文件夹");   // 恢复默认，后续段落继续用带标签状态
    RECT rc = widget.rect();
    Check(L"D39 恢复默认标签后包围盒复原（仍正方形）", (rc.right - rc.left) == expColW &&
          (rc.bottom - rc.top) == expColH, L"win=" + RectStr(rc));
  }

  // ================= ④-e D25：标签中心恒定对准块（用户上报场景回归）=================
  //   用户实测现象：「在最左侧会出现这种情况」—— 旧实现把标签矩形夹进工作区，
  //   靠边时矩形钉在边界、而文字在矩形内居中 ⇒ 文字相对块偏移。
  //
  //   ⚠⚠ 2026-10-15 复检修正（KI-105，夹具失真 —— 诚实记录推断错在哪）：
  //     本段一度被判定为"断言不可达、应删"。**那个判断是错的**：错在探针格口注入 96 DIP(120px)，
  //     而真机格口是 95px。探针下 `lx = (anchor+60)-60 = anchor ≥ 0` ⇒ 夹取不触发（假象）；
  //     真机下 `lx = (anchor+47)-60 = anchor-13` ⇒ 贴左时**夹取真的会触发**、文字右偏 13px
  //     —— 这正是用户截图里的现象。⇒ 修的是**夹具失真**（探针格口改为 76 DIP=95px），
  //     并**保留**夹取相关断言（现在可达、可被破坏验证）。
  Row(L"\n## D25 标签中心恒定对准块");
  {
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    { const POINT a = widget.anchorForTest(); const RECT wk = mf::WorkAreaForPoint(a);
      widget.DragBy(POINT{(wk.left + 2) - a.x, 0}); }   // 推到锚点可到达的最左处
    const auto& lL = widget.layout();
    const POINT aL = widget.anchorForTest();
    Check(L"贴左时标签中心 == 块中心（恒等式，任何 anchor.x 都成立）",
          // D39：同上的 1px 取整容差（标签宽=格口为奇数时与偶数块宽差 0.5px）
          llabs((long long)(lL.labelRect.left + lL.labelRect.right) -
                (long long)(lL.icon.left + lL.icon.right)) <= 1,
          L"anchor.x=" + std::to_wstring(aL.x) + L" 标签=(" + std::to_wstring(lL.labelRect.left) +
              L"," + std::to_wstring(lL.labelRect.right) + L") 块=(" +
              std::to_wstring(lL.icon.left) + L"," + std::to_wstring(lL.icon.right) + L")");
    Check(L"贴左时块仍在格口内水平居中",
          (lL.icon.left - aL.x) == expPadX,
          L"左留白=" + std::to_wstring(lL.icon.left - aL.x) + L" 期望=" + std::to_wstring(expPadX));
    // ---- KI-105：本场景**真的会触发夹取**（真机几何：格口 95 < 标签带 120）----
    //   `lx = 块中心 − 60 = (anchor+17+60/2) − 60 = anchor − 13`，而 anchor 最小 ≈ workLeft+2
    //   ⇒ `lx ≈ workLeft − 11 < workLeft`：旧实现会把标签左缘**钉到 workLeft**、
    //   文字在矩形内居中 ⇒ 相对块右偏 11px（正是用户截图里的现象）。
    // ⚠⚠ D39 起本条的**形式变了**（如实登记）：标签宽度已收进正方形包围盒（= S = 85px），
    //   此时"标签左缘 < 块左缘"**不再成立也不可能成立**（85 < 120）。
    //   但 D25 真正要守的不变量是"**标签中心 == 块中心**"（禁止因夹取而偏移），
    //   那一条已在上方独立断言。这里改为守**等价且可达**的形式：
    //   标签左右留白相等（= 对称居中），若被夹到 workLeft 则两侧不等、必红。
    {
      const int lw = lL.labelRect.right - lL.labelRect.left;
      const int bx = lL.icon.left + (lL.icon.right - lL.icon.left) / 2;
      const int lcx = (lL.labelRect.left + lL.labelRect.right) / 2;
      Check(L"D39 贴左时标签左右留白相等且中心对准块（夹取会破坏该等式）",
            (lL.labelRect.left - lL.widget.left) == (lL.widget.right - lL.labelRect.right) &&
                lcx == bx,
            L"标签宽=" + std::to_wstring(lw) + L" 标签左距窗=" +
                std::to_wstring(lL.labelRect.left - lL.widget.left) + L" 右距窗=" +
                std::to_wstring(lL.widget.right - lL.labelRect.right) + L" 标签中心=" +
                std::to_wstring(lcx) + L" 块中心=" + std::to_wstring(bx));
    }
    // 复位到中部，避免影响后续段落
    { const POINT a = widget.anchorForTest(); const RECT wk = mf::WorkAreaForPoint(a);
      widget.DragBy(POINT{(wk.left + 200) - a.x, (wk.top + 200) - a.y}); }
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  }

  // ================= ④-f D25：超长名字必须末尾省略号（不溢出、不硬裁）=================
  //   用户选定"末尾省略号"。判据（像素级，不靠"看起来对"）：
  //   名字远超标签带宽时，仍必须在标签矩形右缘**之外**没有文字像素 ⇒ 已截断。
  Row(L"\n## D25 超长标签：末尾省略号截断");
  {
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.SetLabel(L"这是一个非常非常非常长的文件夹名字用来测试超长截断行为ABCDEFG");
    const auto& lc = widget.layout();
    const RECT lr = lc.labelRect;
    // 渲染到内存缓冲（走产品渲染路径），检查标签矩形右侧外是否有白字像素
    RenderSurface surf;
    const bool rendered = widget.RenderToSurface(1.0, &surf);
    Check(L"超长标签渲染成功", rendered, L"");
    if (rendered) {
      // 表面坐标 = widget 原点；把"标签矩形右侧外 40px 带"换算进表面坐标
      int outside = 0;
      const int x0 = lr.right - lc.widget.left + 2;         // 标签右缘外侧
      const int x1 = lr.right - lc.widget.left + 40;
      const int y0 = lr.top - lc.widget.top;
      const int y1 = lr.bottom - lc.widget.top;
      // ⚠ D56（KI-176）：循环变量原名 y/x，与外层同名（C4456 遮蔽）⇒ 改名 sy/sx。
      for (int sy = (y0 < 0 ? 0 : y0); sy < y1 && sy < surf.h; ++sy) {
        for (int sx = (x0 < 0 ? 0 : x0); sx < x1 && sx < surf.w; ++sx) {
          const uint8_t* pxl = surf.Px(sx, sy);
          if (pxl[3] > 40) ++outside;                       // 有可见像素
        }
      }
      Check(L"超长名字不溢出标签右缘（已按末尾省略号截断）", outside == 0,
            L"标签右缘外可见像素=" + std::to_wstring(outside) + L"  band x∈[" +
                std::to_wstring(x0) + L"," + std::to_wstring(x1) + L") surf=" +
                std::to_wstring(surf.w) + L"x" + std::to_wstring(surf.h));
    }
    widget.SetLabel(L"文件夹");   // 复位
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  }

  // ================= ⑤ 动画（B4 切片 4） =================
  Row(L"\n## 动画（展开 500ms / 收起 360ms —— D30 契约变更后）");
  {
    // ★★ 2026-10-14 关键前置：本机 `SPI_GETCLIENTAREAANIMATION` **实测 = 0**
    //   （设置→辅助功能→视觉效果→"动画效果"关闭；与注册表 MinAnimate=1 是**两个**设置，
    //    前者才是 UI-v4 §7「降级」引用的那个）。而本段断言的是**动画本身的行为**。
    //   ⇒ 若不把开关钉死，这一段就在**断言一个契约说本机应当禁用的行为**，
    //     于是同一份代码"在动画关的机器上必红、在开的机器上必绿"——**结论依赖机器状态**，
    //     正是本项目明令禁止的（时钟注入就是为了消除这类依赖）。
    //   故：本段**强制开**；降级行为另设独立段落断言（下 ⑤-c），两件事分开验。
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    // ⚠ 探针**没有消息循环**，动画帧由 WM_TIMER 驱动 —— 所以必须自己 TickAnimation()。
    //   这本身也是一条验收：Tick 的返回值就是"本帧该不该重绘"，动画结束必须转 false。
    widget.ResetFrameStats();
    const bool started = widget.SetExpanded(true);
    Check(L"展开启动动画", started && widget.animating(), L"animating=1");

    int ticks = 0;
    const double t0 = mf::Animator{}.Now();
    while (widget.animating() && ticks < 400) {
      if (widget.TickAnimation()) ++ticks;
      Sleep(2);   // 让真实时钟前进，动画才能推进到结束
    }
    const double elapsed = mf::Animator{}.Now() - t0;
    // ---- D45（2026-10-16 用户：「不锁帧率了」）判据随之改变 ----
    //   原判据（D35）：`ticks == kFrameLockCount`（帧数**精确** 60，时长只记不判）。
    //     D35 的理由是"帧数锁定后时长是**结果**、不是契约"。
    //   现在取消锁定 ⇒ **时长重新成为契约**，帧数变成**结果**（= 时长 ÷ 刷新周期）。
    //   ⇒ 判据换成「时长 ≈ 契约」，帧数只记不判。
    //   ⚠ 容差由来（实测，不拍脑袋）：展开契约 500ms，弹簧按 `Omega0ForDuration(500)` 标定、
    //     由几何静止判据停下 ⇒ 实测落在契约附近（见下方打印）。容差取 **±25%**：
    //     下界防"没播动画/秒退"，上界防"停在半路/爬太久"，同时容忍探针循环的 `Sleep(2)` 粒度。
    Check(L"D45 展开动画时长 ≈ 500ms 契约（±25%，取消帧数锁定后时长即契约）",
          elapsed >= 375.0 && elapsed <= 625.0,
          L"实测=" + std::to_wstring((int)elapsed) + L"ms 契约=500ms 容差=[375,625] "
          L"帧数=" + std::to_wstring(ticks) + L"（帧数仅诊断 —— D45 起它是结果不是契约）");
    Check(L"动画期间持续出帧", ticks >= 10, L"ticks=" + std::to_wstring(ticks));
    Check(L"动画结束后不再出帧（零重绘）", !widget.TickAnimation(), L"");
    // 帧时统计（A3）：本机是开发机，负载不可控，故只断言"统计被采集到 + 无异常值"
    Check(L"帧时统计已采集", widget.framesInWindow() > 0 && widget.maxFrameMs() >= 0.0,
          L"frames=" + std::to_wstring(widget.framesInWindow()) + L" maxMs=" +
              std::to_wstring((int)widget.maxFrameMs()));
    Check(L"超预算帧比例 < 20%（开发机负载放宽）",
          widget.framesInWindow() == 0 ||
              (double)widget.overBudgetFrames() / (double)widget.framesInWindow() < 0.20,
          L"over=" + std::to_wstring(widget.overBudgetFrames()) + L"/" +
              std::to_wstring(widget.framesInWindow()));
  }
  {
    // 收起动画（360ms —— D30 契约变更后）
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    widget.ResetFrameStats();
    const bool started = widget.SetExpanded(false);
    Check(L"收起启动动画", started && widget.animating(), L"");
    int ticks = 0;
    const double tC0 = mf::Animator{}.Now();
    while (widget.animating() && ticks < 400) {
      if (widget.TickAnimation()) ++ticks;
      Sleep(2);
    }
    const double collapseElapsed = mf::Animator{}.Now() - tC0;
    Check(L"D39 收起动画结束且窗口回正方形包围盒", !widget.animating() &&
          (widget.rect().right - widget.rect().left) == expColW &&
          (widget.rect().bottom - widget.rect().top) == expColH,
          L"ticks=" + std::to_wstring(ticks) + L" win=" + RectStr(widget.rect()) + L" 期望=" +
              std::to_wstring(expColW) + L"x" + std::to_wstring(expColH));
    // ---- D45：收起时长**回到 360ms 契约**（这正是取消锁帧要解决的问题）----
    //   ⚠ 实测对照（本轮）：锁帧时收起恒为 ~531ms（1.48x 契约，因为它被锁成与展开同帧数）；
    //     取消锁帧后按时长契约驱动 ⇒ 应落回 360ms 附近。
    //   容差 ±25%：下界防"秒退"，上界防"没走完/爬太久"。
    Check(L"D45 收起动画时长 ≈ 360ms 契约（±25%，锁帧时恒为 ~531ms）",
          collapseElapsed >= 270.0 && collapseElapsed <= 450.0,
          L"实测=" + std::to_wstring((int)collapseElapsed) + L"ms 契约=360ms 容差=[270,450] "
          L"帧数=" + std::to_wstring(ticks) + L"（帧数仅诊断）");
  }

  // ================= ⑤-b 反向连续性 + 动画期命中（2026-10-21） =================
  //   两个都是用户能直接看到的"抽一下"，且都来自**同一类错误：画面是中间态、判定用终态**。
  //     · 反向：旧 `Start()` 把 progress 归零，而收起的几何是 t=1−progress
  //       ⇒ 展开到一半点外部，窗口**先跳到全尺寸**再收缩。
  //     · 命中：`hitTable_` 是终态几何，面板以块中心为中心 ⇒ 终态的中间格正好盖住
  //       "原来图标那一点" ⇒ 展开中再点图标会命中 cells[4]（启动/拖拽条目）。
  //   用**虚拟时钟**把"反向发生在 52%"钉成确定事实，不依赖机器负载。
  Row(L"\n## 反向连续性与动画期命中（2026-10-21）");
  {
    auto sameRect = [](const RECT& a, const RECT& b) {
      return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
    };
    double fakeNow = 0.0;
    widget.animatorForTest().SetClock([&fakeNow]() { return fakeNow; });
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    // 上段末尾已收起；点取"块中心"（收起态 layout.icon == 块，屏幕坐标）
    const RECT blk = widget.layout().icon;
    const POINT pBlk{(blk.left + blk.right) / 2, (blk.top + blk.bottom) / 2};

    widget.SetExpanded(true);
    fakeNow = 100.0;   // 500ms 的 20% ⇒ 弹簧值 ≈0.524
    widget.TickAnimation();
    const double pExpand = widget.animatorForTest().progress();
    const RECT rExpand = widget.rect();

    int hitCell = -1;
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pBlk, &hitCell);
    Check(L"动画期命中：块中心不再命中终态条目格（防误启动/误拖拽）",
          hp != mf::FolderWindow::HitPart::Cell,
          L"命中=" + std::to_wstring((int)hp) + L" 格号=" + std::to_wstring(hitCell) +
              L"（修复前会命中 cells[4]）");
    Check(L"动画期命中：当前玻璃内一律算内部（不因动画而收起）",
          hp == mf::FolderWindow::HitPart::Panel, L"命中=" + std::to_wstring((int)hp));

    const bool reversed = widget.SetExpanded(false);
    const double pCollapse = widget.animatorForTest().progress();
    Check(L"反向启动：状态切换成功且仍在动画中", reversed && widget.animating(), L"");
    Check(L"反向接续：收起起点 == 1 − 展开进度（几何连续）",
          std::fabs(pCollapse - (1.0 - pExpand)) <= 1e-12,
          L"p展开=" + std::to_wstring(pExpand) + L" 收起起点=" + std::to_wstring(pCollapse));
    const RECT rReversed = widget.rect();
    Check(L"反向首帧：窗口矩形不跳变（修前会先跳到终态）", sameRect(rExpand, rReversed),
          L"前=" + RectStr(rExpand) + L" 后=" + RectStr(rReversed));
    const int wantSeg = (int)std::lround(360.0 * (1.0 - pCollapse));
    Check(L"反向段时长按剩余距离缩放（不再用整段 360ms 爬一小截）",
          widget.animatorForTest().effectiveDurationMs() == wantSeg,
          L"实测=" + std::to_wstring(widget.animatorForTest().effectiveDurationMs()) +
              L"ms 期望=" + std::to_wstring(wantSeg) + L"ms（=360×剩余距离）");

    fakeNow = 5000.0;
    int guard = 0;
    while (widget.animating() && guard++ < 50) widget.TickAnimation();
    Check(L"反向段能正常结束并落回收起包围盒",
          !widget.animating() && sameRect(widget.rect(), widget.layout().collapsedWidgetRect),
          L"win=" + RectStr(widget.rect()) + L" 收起=" +
              RectStr(widget.layout().collapsedWidgetRect));

    widget.animatorForTest().SetClock(mf::Animator::Clock{});   // 恢复真实时钟，别泄漏给后续段落
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
  }

  // ================= ⑤-c 缓动曲线正确性（2026-10-14 修正的回归门）=================
  // 为什么必须单独立段：旧实现 `1-(1-t)^3` 把**参数式 y(t)** 当成了 CSS 的
  //   "**x 处的 y**"，最大偏差 0.2658 进度（≈80ms/300ms，出现在 x≈0.18）。
  //   ⚠ 2026-10-15 契约变更（D30）：展开曲线改为 `cubic-bezier(.4,0,.2,1)`、时长 500ms。
  //     本段的期望值**同步更新**为独立复算值（tools/recheck/mock-transition-timing.py 的求解器）：
  //     0.2→0.133947  0.4→0.613595  0.6→0.875968  0.8→0.975268
  Row(L"\n## 缓动曲线（cubic-bezier 语义：x 处的 y，而非 y(t)）");
  {
    struct Case { double x; double want; };
    // 展开 cubic-bezier(.4,0,.2,1)：四个独立复算点（500ms，Material standard）
    const Case expand[] = {{0.2, 0.133947}, {0.4, 0.613595}, {0.6, 0.875968}, {0.8, 0.975268}};
    for (const Case& c : expand) {
      const double got = mf::Animator::EaseWith(c.x, 0.4, 0.0, 0.2, 1.0);
      const std::wstring nm = L"展开曲线 cubic-bezier(.4,0,.2,1) @ x=" + std::to_wstring(c.x);
      Check(nm.c_str(),
            std::fabs(got - c.want) < 1e-5,
            L"实测=" + std::to_wstring(got) + L" 期望=" + std::to_wstring(c.want));
    }
    // 与"旧实现"必须**可区分**：若有人改回 1-(1-t)^3，下面这条必须报红
    {
      const double bez = mf::Animator::EaseWith(0.2, 0.4, 0.0, 0.2, 1.0);
      const double oldImpl = 1.0 - std::pow(1.0 - 0.2, 3.0);
      Check(L"展开曲线与旧实现 1-(1-t)^3 可区分（@x=0.2 差 >0.2）",
            std::fabs(bez - oldImpl) > 0.2,
            L"bezier=" + std::to_wstring(bez) + L" 旧=" + std::to_wstring(oldImpl));
    }
    // 收起 cubic-bezier(.4,0,.6,1)：关于 (0.5,0.5) 中心对称 ⇒ x=0.5 处恰为 0.5
    {
      const double half = mf::Animator::EaseWith(0.5, 0.4, 0.0, 0.6, 1.0);
      Check(L"收起曲线 cubic-bezier(.4,0,.6,1) @ x=0.5 → 0.5（对称性）",
            std::fabs(half - 0.5) < 1e-6, L"实测=" + std::to_wstring(half));
    }
    // 端点与单调性（对三条曲线统一验；单调性用密集采样）
    for (int which = 0; which < 3; ++which) {
      const wchar_t* nm = (which == 0) ? L"展开" : (which == 1) ? L"收起" : L"翻页";
      double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
      if (which == 0) { x1 = 0.4; y1 = 0.0; x2 = 0.2; y2 = 1.0; }
      else if (which == 1) { x1 = 0.4; y1 = 0.0; x2 = 0.6; y2 = 1.0; }
      else { x1 = 0.0; y1 = 0.0; x2 = 0.58; y2 = 1.0; }
      const double e0 = mf::Animator::EaseWith(0.0, x1, y1, x2, y2);
      const double e1 = mf::Animator::EaseWith(1.0, x1, y1, x2, y2);
      bool mono = true;
      double prev = -1.0;
      for (int i = 0; i <= 1000; ++i) {
        const double ev = mf::Animator::EaseWith(i / 1000.0, x1, y1, x2, y2);
        if (ev < prev - 1e-9) { mono = false; break; }
        prev = ev;
      }
      const std::wstring nmStr = std::wstring(nm) + L"曲线：端点 0→1 且单调不减";
      Check(nmStr.c_str(),
            std::fabs(e0) < 1e-12 && std::fabs(e1 - 1.0) < 1e-12 && mono,
            std::wstring(L"Ease(0)=") + std::to_wstring(e0) + L" Ease(1)=" + std::to_wstring(e1) +
                L" 单调=" + (mono ? L"1" : L"0"));
    }
    // 无过冲（本曲线**不是**弹簧；"近似弹簧"是措辞不严谨）——用值域断言钉住这个事实
    {
      double ymax = -1e9;
      for (int i = 0; i <= 10000; ++i) {
        const double yv = mf::Animator::EaseWith(i / 10000.0, 0.4, 0.0, 0.2, 1.0);
        if (yv > ymax) ymax = yv;
      }
      Check(L"展开曲线无过冲（y 最大值恰为 1.0，非弹簧）", ymax <= 1.0 + 1e-9 && ymax > 0.999,
            L"实测 ymax=" + std::to_wstring(ymax));
    }
    // 非法横坐标控制点（x1/x2 越界 ⇒ 曲线不单调、反解无意义）必须退回线性、**绝不出 NaN**
    {
      const double bad = mf::Animator::EaseWith(0.5, 1.5, 0.0, 0.5, 1.0);
      Check(L"对抗性输入：x 控制点越界 → 退化为线性且非 NaN",
            !std::isnan(bad) && std::fabs(bad - 0.5) < 1e-12, L"实测=" + std::to_wstring(bad));
      const double nanIn = mf::Animator::EaseWith(std::nan(""), 0.4, 0.0, 0.2, 1.0);
      Check(L"对抗性输入：传入 NaN → 不产生未定义值",
            !std::isnan(nanIn), L"实测=" + std::to_wstring(nanIn));
    }

    // ★★ 关键：以上都只测了**静态求解器** `EaseWith`。而产品走的是**实例** `Ease()` 分派
    //   （按 AnimKind 选曲线）+ `AdvanceTo()` 推进。**只测求解器 = 分派器无人看管** ——
    //   这正是一次门禁 0 双向证明当场抓到的盲区：把 Expand 分支改回 `1-(1-t)^3`，
    //   上面 12 条断言**全绿**（因为它们是直接调 EaseWith 的），缺陷从门禁底下走过去了。
    //   ⇒ 必须用**真实路径**（Start + AdvanceTo，注入虚拟时钟）断言 progress 的数值。
    //   这正是 KI-082「断言没触达被测机制」的同族第四次，故这里显式留注。
    //
    // ⚠⚠ 2026-10-16（D41）**期望值来源变更**：驱动已由"时长 + cubic-bezier"改为**物理弹簧**
    //   （用户：「能不能完全复刻苹果那样的丝滑效果」⇒ 选"两步都做"）。
    //   因此本条不再断言"bezier 曲线上的点"，改为断言**弹簧解析解**在同一时刻的取值 ——
    //   且期望值**独立复算**（不调产品的 SpringValueAt，避免同义反复）：
    //     ζ = damping/(2√(k·m))；标定口径见 Animator.h 的 Omega0ForDuration（D53 = 值口径）；**欠阻尼分支**
    //     `y(t) = 1 − e^(−ζω₀t)[cos(ω₁t) + (ζω₀/ω₁)·sin(ω₁t)]`
    //   ⚠⚠ 2026-10-16（D42）ζ 由 0.997 调到 **0.80**（苹果区间）⇒ 期望值随 ζ 改变。
    //   ⚠⚠ 2026-10-16（D45）**取消帧数锁定**后，生长类动画首次真正走弹簧，
    //     当场暴露出 ω₀ 标定的口径错误（欠阻尼下用"瞬时残差"判静止 ⇒ 提前停）；
    //     标定口径：D41 临界支 6.6384 → D45 包络 4.60517 → **D53 值口径（本轮）**，
    //     且 `Omega0ForDuration` 带 ζ 参数 ⇒ **本组期望值全部随之重算**。
    //     期望值来源：`tools/recheck/mock-d53-shape.py`（独立复算，不调产品函数）。
    //   ⚠⚠ **ζ 必须由产品默认 SpringConfig 派生，不能沿用"0.80"这个近似值** ——
    //     实测踩过：配置 (k=170,c=20.86,m=1) 派生的 ζ = **0.799944483368**，
    //     与字面 0.80 差 5.55e-5，足以让本组 1e-5 容差的断言**全红**（差 4.4e-5）。
    //     ⇒ 下面用 `springForTest()` 派生，保证探针与产品对 ζ 的理解**同源**（KI-102 同族教训）。
    //   ⚠ **x=0.8 处实测 1.010989 > 1 —— 那是过冲**（"苹果味"的来源，不是缺陷）。
    //     故本组断言不能写成"progress ≤ 1"；过冲的存在与幅度另由专门用例断言（见下）。
    // ⚠⚠ 2026-10-16（D53）**口径第三次修正**：期望值由"包络口径"改为"**值口径**"。
    //   为什么（逐帧实测，known-issues §47 KI-168）：包络到 1% 时**值**还可以差 1.36%，
    //   旧口径 `y(dur)=1.0136`（= 2.45px @275px），而 ζ<1 的弹簧在 **72.3%** 处先穿过 1
    //   ⇒ 渲染侧 `p ≥ 1 → 终态` 把它夹住 ⇒ **运动在 72% 处硬停**（展开 7 帧、收起 6/22 帧
    //   与静止终态**逐字节相同**）。
    //   新口径：φ = atan(√(1−ζ²)/ζ)，形状档取"回落穿越"落在 dur ⇒
    //     ω₁ = (2π − φ)/dur、ω₀ = ω₁/√(1−ζ²) ⇒ **y(dur) ≡ 1**（末帧吸附不再有跳变）。
    //   期望值来源：`tools/recheck/mock-d53-shape.py`（独立复算，不调产品函数）。
    {
      const mf::Animator::SpringConfig dsc{};   // 产品默认配置
      const double zeta = dsc.damping / (2.0 * std::sqrt(dsc.stiffness * dsc.mass));
      // ---- D53 ① 标定的**定义性质**：值在 dur 处落到目标 ----
      //   欠阻尼支（ζ<1，"回落穿越"标定）：**精确**落 1（残差 ≤1e-9）。
      //   临界支（ζ≥1）：数学上**到不了** 1（`1−e^(−x)(1+x)=1` 只在 x→∞ 成立），
      //     标定口径改成"残差恰为 kRestValueTol"（由 kCritSettleExponent 解出）。
      //     ⚠ 2026-10-20（ζ 改 1.0）：必须按支分别断言，否则会把**正确的**临界曲线判成缺陷。
      for (int dur : {500, 360, 220}) {
        const double yd = mf::Animator::SpringValueAtScaled(
            (double)dur, zeta, mf::Animator::Omega0ForDuration(dur, zeta));
        const double resid = std::fabs(yd - 1.0);
        if (zeta < 1.0) {
          Check(L"D53 标定：值在 dur 处**精确**落 1（过冲不再被渲染侧夹掉）",
                resid <= 1e-9,
                L"dur=" + std::to_wstring(dur) + L"ms y(dur)=" + std::to_wstring(yd) +
                    L" 旧口径为 1.013618（残差 2.45px@275px ⇒ 硬化成「运动在 72% 处硬停」）");
        } else {
          Check(L"D53 标定（临界支）：值在 dur 处的残差 == kRestValueTol（亚像素，由 Finish 吸附）",
                std::fabs(resid - mf::Animator::kRestValueTol) <= 1e-4,
                L"dur=" + std::to_wstring(dur) + L"ms y(dur)=" + std::to_wstring(yd) +
                    L" 残差=" + std::to_wstring(resid) + L"（期望 " +
                    std::to_wstring(mf::Animator::kRestValueTol) + L" ≈0.27px @275px）");
        }
      }
      // ---- D53 ② 形状档的**可判定特征** ----
      //   ⚠ 2026-10-20（ζ 由 0.80 改为 1.0 临界阻尼）：**本组必须按 ζ 分支** ——
      //     欠阻尼支的"过冲峰值 = 1 + e^(−ζπ/√(1−ζ²))"在 ζ≥1 时不成立（√(1−ζ²)=0，除零）。
      //     临界支的正确特征是：**单调、零过冲**，且 `y(dur)` 的残差恰为 `kRestValueTol`
      //     （由 `kCritSettleExponent` 标定，见 Omega0ForDuration 的 ζ≥1 支）。
      //     仍然双向：把 ζ 调回 <1（有回弹）⇒ 峰值 > 1 且末值残差 ≈0 ⇒ 本条报红；
      //               把标定改坏（残差不在 kRestValueTol）⇒ 也报红。
      if (zeta < 1.0) {
        const double s = std::sqrt(1.0 - zeta * zeta);
        const double wantPeak = 1.0 + std::exp(-zeta * 3.14159265358979323846 / s);
        const double dur = 500.0;
        const double w0 = mf::Animator::Omega0ForDuration((int)dur, zeta);
        double peak = 0.0, peakAt = 0.0;
        for (int i = 0; i <= 4000; ++i) {
          const double ms = i * 0.25;                       // 0..1000ms
          const double v = mf::Animator::SpringValueAtScaled(ms, zeta, w0);
          if (v > peak) { peak = v; peakAt = ms; }
        }
        Check(L"D53 形状档：过冲峰值 == 1 + e^(−ζπ/√(1−ζ²))（只由 ζ 决定）",
              std::fabs(peak - wantPeak) <= 1e-6,
              L"实测峰值=" + std::to_wstring(peak) + L" 理论=" + std::to_wstring(wantPeak));
        Check(L"D53 形状档：过冲峰值落在契约时长的 50%~60%（动画**中段**，不再在 91% 处）",
              peakAt >= 0.50 * dur && peakAt <= 0.60 * dur,
              L"峰值@ " + std::to_wstring(peakAt) + L"ms（契约 " + std::to_wstring((int)dur) +
                  L"ms；旧口径 455ms = 91%）");
      } else {
        // 临界/过阻尼支：单调逼近 1，永不穿越 ⇒ 用"值残差"标定（D53 口径）
        const double dur = 500.0;
        const double w0 = mf::Animator::Omega0ForDuration((int)dur, zeta);
        double peak = 0.0;
        for (int i = 0; i <= 4000; ++i) {
          const double ms = i * 0.25;
          const double v = mf::Animator::SpringValueAtScaled(ms, zeta, w0);
          if (v > peak) peak = v;
        }
        Check(L"D53 形状档（临界支）：全程**无过冲**（峰值 ≤1，单调逼近）", peak <= 1.0 + 1e-12,
              L"实测峰值=" + std::to_wstring(peak) + L"（>1 说明不是临界支）");
        const double resid = std::fabs(mf::Animator::SpringValueAtScaled(dur, zeta, w0) - 1.0);
        Check(L"D53 形状档（临界支）：y(dur) 残差 == kRestValueTol（临界支的标定口径）",
              std::fabs(resid - mf::Animator::kRestValueTol) <= 1e-4,
              L"实测残差=" + std::to_wstring(resid) + L" 期望=" +
                  std::to_wstring(mf::Animator::kRestValueTol) +
                  L"（残差由 kCritSettleExponent 标定；≈0.27px @275px，末帧吸附不可见）");
      }
      // ---- D53 ③ 临界支（ζ ≥ 1）标定自洽：e^(−x)(1+x) == kRestValueTol ----
      {
        // ⚠ D56（KI-176）：原名 x，与外层同名（C4456 遮蔽）⇒ 改名 critX。
        const double critX = mf::Animator::kCritSettleExponent;
        const double resid = std::exp(-critX) * (1.0 + critX);
        Check(L"D53 临界支标定自洽：e^(−x)(1+x) == kRestValueTol（常数与阈值单一来源）",
              std::fabs(resid - mf::Animator::kRestValueTol) <= 1e-4,
              L"x=" + std::to_wstring(critX) + L" 残差=" + std::to_wstring(resid) + L" 阈值=" +
                  std::to_wstring(mf::Animator::kRestValueTol));
      }
      struct PathCase { mf::AnimKind kind; const wchar_t* nm; double x; double want; };
      // ---- 期望值（ζ=1.0 临界阻尼，独立复算：`1 − e^(−x·k)·(1 + x·k)`，k = kCritSettleExponent）----
      //   ⚠ 2026-10-20 由 D42 的 ζ=0.80「回落穿越」改口径后**全部重算**：
      //     旧值（0.636937 / 0.980247 / 1.014182 / 1.003679 / 1.012284）对应的是"有回弹"那条曲线，
      //     现已作废 —— 不要留着当"参考值"，否则两套口径会互相污染。
      //   ⚠ 三个时长（500/360/220）共用同一组归一化值：ω₀ 随时长缩放 ⇒ y(x) 与 dur 无关。
      const PathCase cases[] = {
          {mf::AnimKind::Expand, L"展开", 0.2, 0.524122},
          {mf::AnimKind::Expand, L"展开", 0.4, 0.865497},
          {mf::AnimKind::Expand, L"展开", 0.6, 0.967743},
          {mf::AnimKind::Expand, L"展开", 0.8, 0.992871},
          {mf::AnimKind::Collapse, L"收起", 0.5, 0.933240},
          {mf::AnimKind::Page, L"翻页", 0.2, 0.524122},
          {mf::AnimKind::Page, L"翻页", 0.5, 0.933240},
      };
      for (const PathCase& c : cases) {
        double fakeNow = 0.0;
        mf::Animator a([&fakeNow]() { return fakeNow; });
        a.SetAnimationsEnabledForTest(true);
        a.Start(c.kind);
        const double dur = (double)a.durationMs();
        fakeNow = c.x * dur;      // 令 t = x
        a.AdvanceTo(fakeNow);
        const double got = a.progress();
        const std::wstring nm = std::wstring(L"真实路径 ") + c.nm + L" @ x=" +
                                std::to_wstring(c.x) + L"（Start+AdvanceTo 而非直接调求解器）";
        Check(nm.c_str(), std::fabs(got - c.want) < 1e-5,
              L"实测=" + std::to_wstring(got) + L" 期望=" + std::to_wstring(c.want));
      }

      // ---- D42 → D33（2026-10-20 用户：「把弹性改小，最好是不出现抖动」）：**无可见回弹** ----
      //   ⚠ 契约已变更：原 D42 要求"存在**可辨**过冲（峰值 1.5%~2%）"，
      //     用户明确要求把弹性改小 ⇒ 现要求"**无可见**过冲（≤0.05%）"。
      //     这不是"把断言放宽"，而是**换成对另一侧的守护**（见下两条，仍是双向的）：
      //     · 若有人把 ζ 调回 0.80（回弹 1.5%）⇒ 峰值 > 1.0005 ⇒ 报红（防止静默回退到弹）；
      //     · 若有人把过冲**抹平**成硬停（例如渲染侧 p≥1 夹取，D53 修过）或曲线坏成不收敛
      //       ⇒ 峰值 < 0.9999 或 NaN ⇒ 同样报红。
      //   判据（两条，双向）：
      //     ① 峰值 ∈ [0.9999, 1.0005]（ζ=0.95 ⇒ 理论 +0.007%）
      //     ② 必然收敛：足够长时间后 |值−1| ≤ 1e-2
      {
        const double dur = 500.0;
        const double z = dsc.damping / (2.0 * std::sqrt(dsc.stiffness * dsc.mass));
        double peak = 0.0;
        double peakAt = 0.0;
        for (int i = 0; i <= 2400; ++i) {
          const double ms = i * 0.25;   // 0..600ms，0.25ms 步长（更细，避免采样错过峰顶）
          const double v = mf::Animator::SpringValueAtScaled(
              ms, z, mf::Animator::Omega0ForDuration((int)dur, z));
          if (v > peak) { peak = v; peakAt = ms; }
        }
        Check(L"D33 弹簧**无可见回弹**（ζ=1.0 临界阻尼：峰值 ≤1.0005；回弹变明显即报红）",
              peak >= 0.99 && peak <= 1.0005,
              L"峰值=" + std::to_wstring(peak) + L" @ " + std::to_wstring((int)peakAt) +
                  L"ms（期望 0.99~1.0005；>1.0005 说明回弹变明显 ⇒ 弹性又被调大了；"
                  L"临界阻尼单调逼近 1，故峰值略小于 1 是正常的）");
        const double tail = mf::Animator::SpringValueAtScaled(
            3000.0, z, mf::Animator::Omega0ForDuration((int)dur, z));
        Check(L"D42 弹簧必然**收敛**到终值（不振荡不止）", std::fabs(tail - 1.0) <= 1e-2,
              L"t=3000ms 值=" + std::to_wstring(tail));
      }
      // 时长分派也是产品行为（500/360/220 三条 —— 2026-10-15 D30 后的值），
      //   一并从**实例**读，避免只读常量
      {
        struct DurCase { mf::AnimKind kind; const wchar_t* nm; int want; };
        const DurCase durs[] = {{mf::AnimKind::Expand, L"展开", 500},
                                {mf::AnimKind::Collapse, L"收起", 360},
                                {mf::AnimKind::Page, L"翻页", 220}};
        for (const DurCase& d : durs) {
          mf::Animator a;
          a.SetAnimationsEnabledForTest(true);
          a.Start(d.kind);
          const std::wstring nm = std::wstring(L"时长分派（实例）") + d.nm + L" = " +
                                  std::to_wstring(d.want) + L"ms";
          Check(nm.c_str(), a.durationMs() == d.want,
                L"实测=" + std::to_wstring(a.durationMs()));
        }
      }

      // ---- D58（2026-10-21 用户选定「A」）：**视觉位移判停** ----
      //   口径：每帧视觉位移 ≤0.12px（=0.0144px/ms）**且**剩余视觉距离 ≤1px 即停；dur 只作上限。
      //   为什么这样量：墙钟时长受机器负载污染，而"停在哪一帧"是**确定性**的 ——
      //   用虚拟时钟按 8.33ms（120Hz）推进，同一份代码在任何机器上停在同一帧。
      //   两条断言分别钉住（双向，都不是"永不失败"的夹具）：
      //     ① 停点落在预期窗口内：把阈值改松 ⇒ 停得早、改紧/退回 dur ⇒ 停得晚，两头都会红；
      //     ② 末帧吸附量 ≤1px：把 kRestResidualPx 去掉（只按速度停）⇒ 445px 面板上是 1.8px ⇒ 红。
      {
        const double frameMs = 1000.0 / 120.0;   // 本机刷新周期；判据不依赖它（见 vPx/ms 的口径）
        struct RangeCase {
          double range;        // 视觉行程（px）
          const wchar_t* nm;
          double lo, hi;       // 预期停点窗口（ms）
        };
        const RangeCase rs[] = {
            {180.0, L"275px 面板（行程 180px）", 400.0, 445.0},
            {350.0, L"445px 面板（行程 350px）", 435.0, 490.0},
        };
        double prevStop = 0.0;
        for (const RangeCase& rc : rs) {
          double fakeNow = 0.0;
          mf::Animator a([&fakeNow]() { return fakeNow; });
          a.SetAnimationsEnabledForTest(true);
          a.Start(mf::AnimKind::Expand, rc.range);
          const double durCap = (double)a.durationMs();   // 500：只是上限
          double stopAt = -1.0;
          // ⚠ 必须取**停止之前**那一帧的进度：`AdvanceTo` 判停时会调 `Finish()` 把进度精确置 1，
          //   若在判停后再读 `progress()`，残差恒为 0 ⇒ 这条断言会变成"永不失败的夹具"
          //   （本轮第一版就是这么写的，实测打印 0.000000px，当场识破）。
          double shown = 0.0;   // 最后一次**上屏**的进度（AdvanceTo 返回 false 时进度不更新）
          for (int i = 1; i <= 240; ++i) {   // 上限 2s，防死循环
            fakeNow = (double)i * frameMs;
            const bool changed = a.AdvanceTo(fakeNow);
            if (!a.running()) { stopAt = fakeNow; break; }
            if (changed) shown = a.progress();
          }
          const double residPx = std::fabs(shown - 1.0) * rc.range;
          Check((std::wstring(L"D58 视觉判停：") + rc.nm + L" 停点落在预期窗口（dur 只是上限）").c_str(),
                stopAt >= rc.lo && stopAt <= rc.hi && stopAt < durCap,
                L"实测停点=" + std::to_wstring(stopAt) + L"ms（期望 " + std::to_wstring(rc.lo) +
                    L"~" + std::to_wstring(rc.hi) + L"，上限 dur=" + std::to_wstring(durCap) +
                    L"ms；停得早 ⇒ 阈值太松，停得晚/等于 dur ⇒ 判据退回按时间停）");
          Check((std::wstring(L"D58 末帧吸附量 ≤1px：") + rc.nm).c_str(), residPx <= 1.05,
                L"实测=" + std::to_wstring(residPx) +
                    L"px（判据放宽 ⇒ 停得早、这个残差会变大 ⇒ 红。注：本曲线下"
                    L"\"速度不可辨\"与\"剩余 1px\"几乎同时到，故它对\"删掉剩余距离守卫\"不敏感）");
          // 行程越大停得越晚：这就是"按像素判停"有别于"按百分比"的地方（可见位移一致）
          if (prevStop > 0.0) {
            Check(L"D58 行程越大停得越晚（同一套 px 阈值 ⇒ 两块面板停在**同样的可见位移**）",
                  stopAt > prevStop,
                  L"小行程停=" + std::to_wstring(prevStop) + L"ms，大行程停=" +
                      std::to_wstring(stopAt) + L"ms");
          }
          prevStop = stopAt;
        }
      }
    }
  }

  // ================= ⑤-d 动画开关：**默认自己播**，与系统设置解耦（2026-10-15 口径变更） =================
  // 旧契约（UI-v4 §7「降级」）：SPI_GETCLIENTAREAANIMATION=0 ⇒ 所有时长归零、直接切换状态。
  // **该契约已被用户明确否决**：「不能自己做动画效果吗，为什么非要依赖 Windows」。
  // 理由：本动画完全自研（自解 cubic-bezier + QPC 时基 + SetTimer + 自绘 + ULW 合成），
  //   不依赖系统动画设施；把无障碍偏好当硬闸门属过度耦合 —— 本机该开关为关，
  //   旧实现下挂件**永远不播动画**（用户原话"没有落地"）。
  // 新契约：**默认播放**；显式关闭走 `--no-anim`（或下面的 override）。
  Row(L"\n## 动画开关（默认自己播，与系统设置解耦）");
  {
    const bool sysAnim = mf::Animator::SystemAnimationsEnabled();
    Row(std::wstring(L"     本机 SPI_GETCLIENTAREAANIMATION → 动画") + (sysAnim ? L"开" : L"关") +
        L"（**仅诊断**，不再决定是否播放）");

    // ① 关键断言：**默认（未施加任何 override）必须为开**，与系统设置无关。
    //    这条在旧实现下、于本机（sysAnim=false）会**报红** —— 正是它把耦合钉死。
    {
      mf::Animator fresh;   // 全新实例 = 产品默认口径
      Check(L"默认口径：动画为开（不跟随系统「动画效果」）", fresh.animationsEnabled(),
            std::wstring(L"本机系统动画=") + (sysAnim ? L"开" : L"关") +
                L" 但默认仍应为开；实测=" + (fresh.animationsEnabled() ? L"开" : L"关（回归！）"));
      // 时长必须真的是 500ms（而不是被系统设置归零）——必须有 Start 才有意义
      fresh.Start(mf::AnimKind::Expand);
      Check(L"默认口径：展开时长 = 500ms（未被系统设置归零）", fresh.durationMs() == 500,
            L"durationMs=" + std::to_wstring(fresh.durationMs()) + L"（期望 500）");
      fresh.Stop();
    }

    // ② 显式关闭（= `--no-anim`）：时长必须归零且**不进入动画态**
    //    （不进动画态很重要：否则会先渲染一帧 progress=0 的空面板，用户看到一次闪空）
    widget.animatorForTest().SetAnimationsEnabledForTest(false);
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    const bool startedOff = widget.SetExpanded(true);
    Check(L"显式关闭：展开时长归零", widget.animatorForTest().durationMs() == 0,
          L"durationMs=" + std::to_wstring(widget.animatorForTest().durationMs()));
    Check(L"显式关闭：不进入动画态（不闪一帧空面板）", startedOff && !widget.animating(), L"");
    widget.TickAnimation();
    Check(L"显式关闭：展开进度直接为终态 1.0",
          std::fabs(widget.animatorForTest().progress() - 1.0) < 1e-12,
          L"progress=" + std::to_wstring(widget.animatorForTest().progress()));
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    // ③ 显式打开：时长必须恢复（证明上面"归零"确实是开关的效果，而不是恒为 0 的死值）
    widget.animatorForTest().SetAnimationsEnabledForTest(true);
    widget.SetExpanded(true);
    Check(L"显式打开：展开时长恢复 500ms（对照，证归零不是恒 0）",
          widget.animatorForTest().durationMs() == 500,
          L"durationMs=" + std::to_wstring(widget.animatorForTest().durationMs()));
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    // 回到**探针基线**（显式关闭），而不是"产品默认口径"——
    //   否则后续"静止几何"段落会在动画开着的前提下运行而失稳（见文件开头那段说明）。
    //   产品默认口径（= 播动画）已由上面 `fresh` 实例单独断言。
    widget.animatorForTest().SetAnimationsEnabledForTest(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  }

  // ================= ⑤-e DwmFlush 帧节奏对照（实测，不靠推断）=================
  // 契约（设计 §7.8 / UI-v4 §7）要求"动画期间 DwmFlush() 对齐垂直同步"。
  //   但微软文档对 DwmFlush 的定义是"阻塞到下一次 Present / 调用方排队的 **DirectX** 变更落屏"，
  //   **没有任何文档说它能给 GDI + UpdateLayeredWindow 配帧**。
  //   ⇒ 本段用"有它 / 没它"两组实测把这件事变成**数据**，而不是文档推断。
  Row(L"\n## DwmFlush 帧节奏对照（实测）");
  {
    auto runWith = [&](bool flushEnabled, double* outMaxInterval, double* outMaxFrame,
                       int* outTicks) {
      widget.SetDwmFlushDisabledForTest(!flushEnabled);
      widget.animatorForTest().SetAnimationsEnabledForTest(true);
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.ResetFrameStats();
      widget.ResetFrameIntervalStats();
      widget.SetExpanded(true);
      int ticks = 0;
      while (widget.animating() && ticks < 400) {
        if (widget.TickAnimation()) ++ticks;
        Sleep(2);
      }
      *outMaxInterval = widget.maxFrameIntervalMs();
      *outMaxFrame = widget.maxFrameMs();
      *outTicks = ticks;
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    };
    double ivOn = 0, frOn = 0, ivOff = 0, frOff = 0;
    int tkOn = 0, tkOff = 0;
    runWith(true, &ivOn, &frOn, &tkOn);
    runWith(false, &ivOff, &frOff, &tkOff);
    widget.SetDwmFlushDisabledForTest(false);   // 复原产品默认（照契约调用）
    Row(L"     开 DwmFlush：最大帧间隔=" + std::to_wstring((int)ivOn) + L"ms  最大帧耗时=" +
        std::to_wstring((int)frOn) + L"ms  帧数=" + std::to_wstring(tkOn));
    Row(L"     关 DwmFlush：最大帧间隔=" + std::to_wstring((int)ivOff) + L"ms  最大帧耗时=" +
        std::to_wstring((int)frOff) + L"ms  帧数=" + std::to_wstring(tkOff));
    // 只断言"两组都真的跑完了动画"（不预设谁更快 —— 那正是本段要测的东西）。
    //   结论写进证据与 known-issues，而不是在这里造一个可能永远为真的断言。
    Check(L"DwmFlush 对照：两组都完成了动画（数据有效）",
          tkOn >= 10 && tkOff >= 10,
          L"ticksOn=" + std::to_wstring(tkOn) + L" ticksOff=" + std::to_wstring(tkOff));
  }

  // ================= ⑤-b 键盘（设计 §3；原 A21） =================
  Row(L"\n## 键盘（Esc / 1-9 / PageUp·PageDown / Enter）");
  {
    // 展开（瞬态完成动画，避免键盘测试被动画干扰）
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    // ★ 2026-10-14 新增（用户实测暴露）：**键盘的前置条件是窗口真的有键盘焦点**。
    //   此前这一整段全部直接调 `OnKeyDown()`，**跳过了消息路径** ⇒
    //   真机上"窗口从未被激活、收不到 WM_KEYDOWN"这件事**永远测不出来**
    //   （用户试用日志实证：键盘日志 0 条，1-9/Enter/Esc/翻页键全程无效）。
    //   教训同 KI-076：**别只测 handler，要测 handler 被真实触达的前提。**
    {
      const HWND h = widget.hwnd();
      const bool hasFocus = (GetFocus() == h);
      const bool active = (GetForegroundWindow() == h) || (GetActiveWindow() == h);
      Check(L"键盘前置条件：展开后有焦点（否则 WM_KEYDOWN 永不送达）",
            hasFocus || active,
            std::wstring(L"GetFocus()==hwnd? ") + (hasFocus ? L"1" : L"0") + L" 激活=" +
                (active ? L"1" : L"0"));
      Row(L"     实测：hwnd=" + std::to_wstring((uintptr_t)h) + L" focus=" +
          std::to_wstring((uintptr_t)GetFocus()) + L" fg=" +
          std::to_wstring((uintptr_t)GetForegroundWindow()));
    }

    // ★ 真实消息路径：PostMessage(WM_KEYDOWN) 走 WndProc → OnKeyDown（不是直接调函数）
    {
      const HWND h = widget.hwnd();
      const int beforeReal = widget.lastActivatedCell();
      PostMessageW(h, WM_KEYDOWN, '4', 0);
      const DWORD t0 = GetTickCount();
      while (GetTickCount() - t0 < 50) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(4);
      }
      Check(L"键盘真实消息路径：WM_KEYDOWN('4') → 第 4 项",
            widget.lastActivatedCell() == 3 && beforeReal != 3,
            L"before=" + std::to_wstring(beforeReal) + L" after=" +
                std::to_wstring(widget.lastActivatedCell()));
      // Esc 走真实消息路径 → 收起
      PostMessageW(h, WM_KEYDOWN, VK_ESCAPE, 0);
      const DWORD t1 = GetTickCount();
      while (GetTickCount() - t1 < 50) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(4);
      }
      Check(L"键盘真实消息路径：WM_KEYDOWN(Esc) → 收起", !widget.expanded(),
            std::wstring(L"expanded=") + (widget.expanded() ? L"1" : L"0"));
      // 复位回展开态，供后面的直接调用断言继续用
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }

    // ---- D44：**真实 WM_TIMER 路径**的动画时序（用户：「缩放动画卡顿」）----
    //   ⚠⚠ 为什么必须单列（我本轮的量测盲区，如实留痕）：
    //     探针里其它动画段落几乎全是 `while (animating()) { TickAnimation(); Sleep(1); }`
    //     —— **直接调用**，根本不经过 `WM_TIMER` / `kFramesPerWake`。
    //     于是那些段落的"平均间隔"量到的是**探针自己的 `Sleep(1)`**
    //     （而 `Sleep(1)` 会被 15.6ms 的系统定时器粒度量化），**不是产品的帧节拍**。
    //     我据此一度得出"发帧间隔 15.5ms、总时长 930ms"的结论 —— 那是**夹具假象**。
    //   ⇒ 本段用**真消息循环**驱动：`SetExpanded()` 内的 `SetTimer` → `WM_TIMER` →
    //     `TickAnimation()`，与用户点击时**完全同一条路径**。
    //     泵消息用 `PeekMessage` + `MsgWaitForMultipleObjects`（有消息就处理、没有就短等），
    //     **不用 `Sleep`** —— 否则又把自己的量化混进来。
    {
      // 先确保处于"完全展开"的稳定态
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

      auto pumpUntilIdle = [&]() -> DWORD {
        const DWORD t0 = GetTickCount();
        bool started = false;
        while (GetTickCount() - t0 < 8000) {
          MSG m{};
          if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            // ---- D57：**派发前**也要判一次"动画在跑" ----
            //   点火改用自投消息后，那一条消息的 `DispatchMessage` 可能在**返回前**就把整段
            //   动画跑完 ⇒ 只在派发后判 `animating()` 会永远为假，本夹具会空转到 8s 超时
            //   （实测 D45 三条断言由绿转红：展开时长 8515ms）。
            if (!started && widget.animating()) started = true;
            TranslateMessage(&m);
            DispatchMessageW(&m);
            if (!started && widget.animating()) started = true;
            if (started && !widget.animating()) break;
          } else {
            // 没有消息 ⇒ 等到**有消息为止**（与真实消息循环的 GetMessage 等价）。
            //   ⚠⚠ 这里**不能**用短的固定超时（我第一版用 4ms）：`MsgWaitForMultipleObjects`
            //     的超时同样受 15.6ms 定时器粒度量化 ⇒ 没消息时会实等 ~15.6ms，
            //     从而**推迟 WM_TIMER 的派发**，把夹具自己的延迟记到"最大间隔"上
            //     （实测出 38~54ms 的假尖峰，而真实路径不会）。改用 1000ms 只作兜底：
            //     正常情况下每次都是"有消息立即返回"，超时仅在动画卡死时才发生。
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 1000, QS_ALLINPUT);
            if (!started && widget.animating()) started = true;
            if (started && !widget.animating()) break;
          }
        }
        return GetTickCount() - t0;
      };

      // ① 收起（契约 360ms）② 展开（契约 500ms）—— 各跑 3 轮取**最小值**（时长）
      //   同时记录**平均发帧间隔**（取 3 轮里最好的一轮）—— 这才是"卡顿"的正主题：
      //     时长对但帧率掉到 60fps，用户看到的是"一顿一顿"；
      //     时长对且帧间隔 ≈ vsync，才是"丝滑"。
      //   ⚠ 为什么取最小值 / 最好值：实测单次会偶发尖峰。单次判据会**间歇性红**，
      //     而"间歇性红的门禁会训练人忽略红灯"（与本文件 KI-126 同源）。
      //     **结构性**回归则每一轮都差，取最好值仍会红 —— 实测锁帧/按帧数循环时恒为 16.7ms。
      DWORD expandMin = 0xFFFFFFFFu, collapseMin = 0xFFFFFFFFu;
      double bestAvgIntervalMs = 1e9;
      // ---- D54：逐帧分布的度量（"平均"量不出抖动 —— 见 EvalPacing 的说明）----
      //   取"最好的一轮"：与上面时长/平均间隔同一个纪律 —— 实测单次会偶发尖峰，
      //   单次判据会**间歇性红**，而间歇性红的门禁会训练人忽略红灯。
      //   结构性回归（回到 WM_TIMER 节拍）每一轮都差 ⇒ 取最好值仍会红（门禁 0 已证）。
      PacingMetrics bestExpand{}, bestCollapse{};
      double bestExpandScore = 1e9, bestCollapseScore = 1e9;   // 分数 = 抖动率，越小越好
      const double vsyncMs = FolderWindow::CompositionRefreshPeriodMsForTest();
      // ---- D54：3 轮**合并**统计（不用"最好的一轮"）----
      //   为什么合并：抖动是**稀疏事件**（安静机器上旧节拍每次动画只有 1~3 个长间隔，甚至 0 个
      //   —— 门禁 0 实测破坏版有一轮 0%）。取"最好的一轮"等于主动把稀疏信号丢掉，判据会间歇性失守。
      //   合并 3 轮（≈150 个样本）既保留全部信号、又被摊薄 ⇒ 阈值可以稳。
      int movExp = 0, judExp = 0, movCol = 0, judCol = 0;
      double xMeanExp = 0.0, xMeanCol = 0.0;
      int xNExp = 0, xNCol = 0;
      int maxWakeDrives = 0;
      for (int rep = 0; rep < 3; ++rep) {
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        widget.ResetFrameStats();          // 让 framesInWindow 只统计本轮
        widget.SetExpanded(true);
        const DWORD e = pumpUntilIdle();
        const int eFrames = (int)widget.framesInWindow();   // D56（KI-176）：显式收窄，消 C4244
        if (e < expandMin) expandMin = e;
        if (eFrames > 0) {
          const double avg = (double)e / (double)eFrames;
          if (avg < bestAvgIntervalMs) bestAvgIntervalMs = avg;
        }
        const PacingMetrics me = EvalPacing(widget, vsyncMs);
        Row(L"     [D54] 展开第 " + std::to_wstring(rep + 1) + L" 轮：" + PacingStr(me) +
            L" 节拍源=WM_TIMER×" + std::to_wstring(widget.timerWakeDrivesForTest()));
        DumpPacingTrace(dir, L"d54-trace-expand-" + std::to_wstring(rep + 1) + L".txt", widget);
        if (JudderRate(me) < bestExpandScore) { bestExpandScore = JudderRate(me); bestExpand = me; }
        movExp += me.moving; judExp += me.judder;
        xMeanExp += me.intervalMean * (double)(me.frames - 1); xNExp += (me.frames - 1);
        const int wakeExp = widget.timerWakeDrivesForTest();
        if (wakeExp > maxWakeDrives) maxWakeDrives = wakeExp;
        widget.SetExpanded(false);
        const DWORD c = pumpUntilIdle();
        if (c < collapseMin) collapseMin = c;
        const PacingMetrics mc = EvalPacing(widget, vsyncMs);
        Row(L"     [D54] 收起第 " + std::to_wstring(rep + 1) + L" 轮：" + PacingStr(mc) +
            L" 节拍源=WM_TIMER×" + std::to_wstring(widget.timerWakeDrivesForTest()));
        DumpPacingTrace(dir, L"d54-trace-collapse-" + std::to_wstring(rep + 1) + L".txt", widget);
        if (JudderRate(mc) < bestCollapseScore) {
          bestCollapseScore = JudderRate(mc);
          bestCollapse = mc;
        }
        movCol += mc.moving; judCol += mc.judder;
        xMeanCol += mc.intervalMean * (double)(mc.frames - 1); xNCol += (mc.frames - 1);
        const int wakeCol = widget.timerWakeDrivesForTest();
        if (wakeCol > maxWakeDrives) maxWakeDrives = wakeCol;
      }
      Row(L"     真实 WM_TIMER 路径（3 轮取最优）：展开=" + std::to_wstring(expandMin) +
          L"ms（契约 500ms）· 收起=" + std::to_wstring(collapseMin) + L"ms（契约 360ms）"
          L" · 最佳平均发帧间隔=" + std::to_wstring((int)(bestAvgIntervalMs * 10) / 10.0) + L"ms");
      Row(L"     [D54] DWM 合成刷新周期=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) +
          L"ms（本机 120Hz ⇒ 8.33ms；判据全部以它为基准，不写死刷新率）");
      // ---- 改动（D45）：上界按契约收紧到 ±25% ----
      //   取消锁帧后时长**就是契约**（实测展开 500 / 收起 360ms），不再有"锁帧导致收起慢 39%"。
      //   上界取契约 ×1.25 ⇒ 收起 450ms：**能抓住"重新锁成 60 帧"**（那会让收起回到 ~500ms）。
      // ---- D58：上下界都收紧了（原来只有上界 625/450）----
      //   为什么必须收紧上界：D58 让"真实路径"提前结束（视觉判停），但**只有真实路径**会
      //   传视觉行程；若哪天 `SetVisualRangePx` 漏调（本轮就踩过一次 —— 行程算成 0 静默退回
      //   dur 判据，展开 516ms 一点没变），只看 ≤625 是**抓不到**的 ⇒ 上界必须落在
      //   "新判据 ≈437ms" 与 "退回按时间停 ≈516ms" 之间。
      //   加下界：防"阈值被调松/行程算成 10 倍"导致动画几乎立刻结束（那也是门禁该抓的回归）。
      Check(L"D45/D58 真实路径展开时长：437ms 量级（下界 380 / 上界 495；退回按时间停 ≈516ms 会红）",
            expandMin >= 380 && expandMin <= 495,
            L"实测最小=" + std::to_wstring(expandMin) + L"ms（上界 495 用来抓\"行程漏传 ⇒ 退回 dur\"）");
      Check(L"D45/D58 真实路径收起时长：328ms 量级（下界 280 / 上界 352；退回按时间停 ≈375ms 会红）",
            collapseMin >= 280 && collapseMin <= 352,
            L"实测最小=" + std::to_wstring(collapseMin) + L"ms 契约上限=360ms");
      // ---- D45：**发帧节拍**断言（"卡顿"的正主题）----
      //   实测两态（本机 120Hz，单帧 ~9.3ms）：
      //     · 正常（时间预算循环）：平均间隔 **10.0~10.4ms**（≈96~100fps）
      //     · 回归（按帧数循环 / 一唤醒一帧被 15.6ms 粒度卡住）：恒为 **16.7ms**（60fps）
      //   ⇒ 阈值取 **14ms**：落在两态之间，两侧余量 ≥1.2x。
      //   ⚠ 判据用**平均**间隔而不是**最大**间隔：实测每段动画末尾会有一个 30~50ms 的尖峰，
      //     但它发生在 progress 已到 1.01（画面已视觉静止）之后 ⇒ **不可见**，
      //     拿它当判据只会制造间歇性红灯。平均间隔才对应"可见期间是否连续"。
      Check(L"D45 真实路径平均发帧间隔 ≤ 14ms（≈≥70fps；卡在 60fps 时会 ~16.7ms）",
            bestAvgIntervalMs <= 14.0,
            L"实测最佳平均间隔=" + std::to_wstring(bestAvgIntervalMs) + L"ms 上界=14ms"
            L"（按帧数循环的回归实测恒 16.7ms）");
      // ⚠ 曾经想再加一条"下界"（防 kFramesPerWake 过大导致多帧一次冲完），
      //   但**门禁 0 实测否证了它**：把 k 置 8 后时长仍 ~500ms（因为 `DwmFlush` 对
      //   **每一次**调用都按 vsync 阻塞 ⇒ 总时长 = 帧数 × 8.3ms，与 k 无关）。
      //   ⇒ 那条下界**永远不会失败**，属"永不失败的夹具"（与永绿门禁同样危险），故**不加**。
      //     本条留痕以免后人再补一条无效断言。
      //
      // ================= D54（2026-10-16 用户：「让它每一帧都能平滑过渡」）=================
      // 上面那条"平均间隔 ≤14ms"**不敏感**：它正是被 10.0~10.4ms 的差拍节拍一路绿灯放过的判据
      //   （平均 10ms 既不超 14ms，也掩盖了"每 ~5 帧被显示两个刷新周期"）。
      //   本轮补的判据分**两层**（口径的两次修正见 EvalPacing 的头部说明）：
      //     ① **确定性·节拍源**：动画期间"WM_TIMER 唤醒时动画仍在跑"的次数。
      //        自走循环=**1**（进入循环即摘表）；旧节拍=每次唤醒都算 ⇒ **20+**。与机器负载无关。
      //     ② **统计性·抖动率**（3 轮**合并**）：「间隔 > 1.5×刷新周期」∧「该间隔内位移 ≥0.41px」
      //        的样本占可见运动样本的比例。修后实测 **0%**；旧节拍实测 **~5%**（单轮有时 0%，
      //        所以必须合并 3 轮 —— 取"最好的一轮"会把稀疏信号丢掉，判据会间歇性失守，门禁 0 实测）。
      //   ⇒ 阈值：节拍源 ≤2 次；合并抖动率 ≤3%（两侧余量 ~1.7x，且确定性判据兜底）。
      const double pooledJudExp = (movExp > 0) ? (double)judExp / (double)movExp : -1.0;
      const double pooledJudCol = (movCol > 0) ? (double)judCol / (double)movCol : -1.0;
      const double pooledMeanExp = (xNExp > 0) ? xMeanExp / (double)xNExp : 0.0;
      const double pooledMeanCol = (xNCol > 0) ? xMeanCol / (double)xNCol : 0.0;
      Row(L"     [D54] 3 轮合并：展开 抖动=" + std::to_wstring(judExp) + L"/" +
          std::to_wstring(movExp) + L"（" + std::to_wstring((int)(pooledJudExp * 1000) / 10.0) +
          L"%）间隔均值=" + std::to_wstring((int)(pooledMeanExp * 100) / 100.0) + L"ms（" +
          std::to_wstring((int)(pooledMeanExp / (vsyncMs > 0 ? vsyncMs : 1.0) * 100) / 100.0) +
          L"×刷新）· 收起 抖动=" + std::to_wstring(judCol) + L"/" + std::to_wstring(movCol) +
          L"（" + std::to_wstring((int)(pooledJudCol * 1000) / 10.0) + L"%）间隔均值=" +
          std::to_wstring((int)(pooledMeanCol * 100) / 100.0) + L"ms（" +
          std::to_wstring((int)(pooledMeanCol / (vsyncMs > 0 ? vsyncMs : 1.0) * 100) / 100.0) +
          L"×刷新）");
      // 前置 1：刷新周期取到了（否则"几个刷新周期"没有基准）；前置 2：样本够（否则比例是 0/0）
      Check(L"D54 前置：取到 DWM 合成刷新周期（节拍判据的基准；失败则判据无意义）",
            vsyncMs > 0.0,
            L"实测刷新周期=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) + L"ms");
      Check(L"D54 前置：3 轮各采到足够逐帧样本（展开 ≥30 / 收起 ≥20 个间隔，且各有可见运动样本）",
            bestExpand.frames >= 31 && bestCollapse.frames >= 21 && movExp >= 60 && movCol >= 45,
            L"展开样本=" + std::to_wstring(bestExpand.frames) + L"（可见运动 " +
            std::to_wstring(movExp) + L"）收起样本=" + std::to_wstring(bestCollapse.frames) +
            L"（可见运动 " + std::to_wstring(movCol) + L"）");
      // ---- D54-①：**节拍源**（确定性主判据）----
      Check(L"D54 节拍源：动画期间由 WM_TIMER 驱动的次数 ≤2（自走循环=1；旧节拍=20+）",
            maxWakeDrives <= 2,
            L"实测最多=" + std::to_wstring(maxWakeDrives) +
            L" 次（旧节拍在 500ms/8.33ms 下约 20~25 次；>2 即说明节拍又回到定时器手上）");
      // ---- D54-②：**抖动率**（统计性判据，3 轮合并）----
      //   物理含义：画面在明显移动时"停发"了 ⇒ 上一张被显示 ≥2 个刷新周期 = 用户看到的一次"顿"。
      //   ⚠ 口径为什么不是"长间隔占比"：长间隔里有**合法停顿**（过冲顶点速度≈0、收尾每帧位移
      //     <0.5px 时 `AdvanceTo` 按契约"无实质变化不重绘"）—— 把它们算成抖动会让**修好的版本
      //     自己也红**（本轮真实踩过，见 EvalPacing 头部的坑②与逐帧 trace）。
      Check(L"D54 平滑度：展开 3 轮合并抖动率 ≤3%（旧节拍实测 ~5%）",
            pooledJudExp >= 0.0 && pooledJudExp <= 0.03,
            L"展开实测=" + std::to_wstring((int)(pooledJudExp * 1000) / 10.0) + L"%（抖动 " +
            std::to_wstring(judExp) + L"/可见运动 " + std::to_wstring(movExp) + L"）上界=3%");
      Check(L"D54 平滑度：收起 3 轮合并抖动率 ≤3%（旧节拍实测 ~5%）",
            pooledJudCol >= 0.0 && pooledJudCol <= 0.03,
            L"收起实测=" + std::to_wstring((int)(pooledJudCol * 1000) / 10.0) + L"%（抖动 " +
            std::to_wstring(judCol) + L"/可见运动 " + std::to_wstring(movCol) + L"）上界=3%");
      // ---- D54-③：可见运动样本的间隔中位数 ≈ 1 个刷新周期（守 D45 那类回归）----
      //   它**不**判别 D54 这次的差拍（差拍下中位数也是 8.4ms —— 因为唤醒内那两帧本来就挨着），
      //   它挡的是"帧率被锁 60fps / 一唤醒一帧"（中位数会变成 2.0×）。断言名里写明这一点。
      Check(L"D54 粗判据：展开发帧间隔中位数 ≤1.15×刷新周期（守锁帧回归，不判别差拍）",
            vsyncMs > 0.0 && bestExpand.movingMedian > 0.0 &&
                bestExpand.movingMedian <= 1.15 * vsyncMs,
            L"实测中位=" + std::to_wstring((int)(bestExpand.movingMedian * 100) / 100.0) +
            L"ms vsync=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) + L"ms（锁 60fps 时 ≈2.0×）");
      Check(L"D54 粗判据：收起发帧间隔中位数 ≤1.15×刷新周期（守锁帧回归，不判别差拍）",
            vsyncMs > 0.0 && bestCollapse.movingMedian > 0.0 &&
                bestCollapse.movingMedian <= 1.15 * vsyncMs,
            L"实测中位=" + std::to_wstring((int)(bestCollapse.movingMedian * 100) / 100.0) +
            L"ms vsync=" + std::to_wstring((int)(vsyncMs * 100) / 100.0) + L"ms");
      // ---- D54-④：位移比只作**粗判据**（实测它对本轮问题不敏感：位移比里混着弹簧自身的
      //   加速曲线，修前 1.52~1.79 / 修后 1.26~1.75 重叠）。留一条宽松上界挡"三周期级"的粗暴卡顿。----
      Check(L"D54 粗判据：展开相邻帧位移比 P90 ≤2.5（只挡粗卡顿；主判据是节拍源+抖动率）",
            bestExpand.stepP90 <= 2.5,
            L"实测 P90=" + std::to_wstring((int)(bestExpand.stepP90 * 100) / 100.0) +
            L" 中位=" + std::to_wstring((int)(bestExpand.stepMedian * 100) / 100.0) + L" 上界=2.5");
      // 复位：供后续段落继续用（后续多为直接调用驱动）
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }

    widget.OnKeyDown('3');
    Check(L"键盘 3 → 启动当前页第 3 项", widget.lastActivatedCell() == 2,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    widget.OnKeyDown(VK_RETURN);    Check(L"Enter → 启动聚焦项", widget.lastActivatedCell() == 2,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    widget.OnKeyDown('9');
    Check(L"键盘 9 → 当前页第 9 项", widget.lastActivatedCell() == 8,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    // 9 键之外的键不得触发启动
    const int before = widget.lastActivatedCell();
    widget.OnKeyDown('A');
    widget.OnKeyDown(VK_TAB);
    Check(L"非 1-9/Enter 键不触发启动", widget.lastActivatedCell() == before,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    // 翻页键：只有 1 页时应无变化（不越界）
    const int pg = widget.page();
    widget.OnKeyDown(VK_NEXT);
    widget.OnKeyDown(VK_PRIOR);
    Check(L"单页时翻页键不改变页", widget.page() == pg, L"page=" + std::to_wstring(widget.page()));
    // Esc 收起
    widget.OnKeyDown(VK_ESCAPE);
    Check(L"Esc → 收起", !widget.expanded(), L"expanded=0");
  }

  // ================= ⑥ 越界翻页 =================
  Row(L"\n## 翻页收窄");
  {
    // 21 项 @5×4 → 2 页
    std::vector<mf::FolderWindow::Item> many;
    for (int i = 0; i < 21; ++i) {
      mf::FolderWindow::Item it;
      it.name = L"条目 " + std::to_wstring(i);
      it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
      many.push_back(it);
    }
    widget.SetGrid(mf::GridSpec{5, 4});
    widget.SetItems(std::move(many));
    widget.RelayoutAndRedraw();
    Check(L"21 项 @5x4 → pageCount=2", widget.pageCount() == 2, L"pageCount=" + std::to_wstring(widget.pageCount()));
    // 同样纪律：先执行、再断言（SetPage 有副作用，不能和 page() 混在同一个表达式里）
    const bool movedToEnd = widget.SetPage(99);
    const int pEnd = widget.page();
    Check(L"翻到越界页被收窄", movedToEnd && pEnd == 1, L"page=" + std::to_wstring(pEnd));
    const bool movedTo0 = widget.SetPage(0);
    const int p0 = widget.page();
    Check(L"翻回第 0 页", movedTo0 && p0 == 0, L"page=" + std::to_wstring(p0));
    Check(L"越界翻页后 itemsOnPage 仍 = 20",
          widget.layout().itemsOnPage == 20, L"itemsOnPage=" + std::to_wstring(widget.layout().itemsOnPage));
  }

  // ================= ⑥-b 拖动挂件本体（B4 停等点补充） =================
  Row(L"\n## 拖动挂件本体");
  {
    // 复位到收起态 + 3×3，避免上一段翻页/展开状态干扰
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
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.RelayoutAndRedraw();

    const RECT before = widget.rect();
    const POINT anchorBefore = widget.anchorForTest();

    // ① 拖动（与真实鼠标同一条路径：改 lastPos_ + RelayoutAndRedraw）
    widget.DragBy(POINT{120, 60});
    const RECT after = widget.rect();
    Check(L"拖动后窗口整体位移 (120,60)",
          (after.left - before.left) == 120 && (after.top - before.top) == 60,
          L"before=(" + std::to_wstring(before.left) + L"," + std::to_wstring(before.top) + L") after=(" +
              std::to_wstring(after.left) + L"," + std::to_wstring(after.top) + L")");
    Check(L"拖动不改变窗口尺寸", (after.right - after.left) == (before.right - before.left) &&
          (after.bottom - after.top) == (before.bottom - before.top), L"");
    // B4k/D24：锚点跟随位移；块在格口内居中 ⇒ icon.left = anchor.x + (格口−块)/2，
    //   icon.top = anchor.y + 纵向留白（不再是 icon == anchor）。
    const POINT anchorAfter = widget.anchorForTest();
    Check(L"布局锚点跟着拖动走 (+120,+60)，块保持格内居中",
          (anchorAfter.x - anchorBefore.x) == 120 && (anchorAfter.y - anchorBefore.y) == 60 &&
              widget.layout().icon.left == anchorAfter.x + expPadX &&
              widget.layout().icon.top == anchorAfter.y + pxTopPad,
          L"anchorBefore=(" + std::to_wstring(anchorBefore.x) + L"," +
              std::to_wstring(anchorBefore.y) + L") anchorAfter=(" +
              std::to_wstring(anchorAfter.x) + L"," + std::to_wstring(anchorAfter.y) +
              L") icon=" + RectStr(widget.layout().icon) + L" 期望左留白=" +
              std::to_wstring(expPadX) + L" 上留白=" + std::to_wstring(pxTopPad));

    // ---- ①-b KI-229（2026-10-27，用户上报「拖动小窗时玻璃背景闪动」）----
    //   判据：拖动**不得**让背板断流。
    //   机理（修前）：`MaybePrewarmBackdrop()` 挂在每次重排末尾，拖动时面板几何每帧变
    //     ⇒ `geomChanged` 恒真 ⇒ 每帧 `backdropCur_.reset()`；而补抓有 120ms 节流
    //     ⇒ 一个窗口里 ~14 帧没有背板、1 帧有 ⇒ GlassShader 的 `hasBg` 在
    //     `glassOpacity` / `tint.baseAlpha` 之间跳变 = 整块闪动。
    //   为什么用**合成背板**而不是等真实快照：PrintWindow(Progman) 要 40–55ms 且依赖桌面状态，
    //     门禁里既慢又不确定；而"作废/断流"是纯逻辑判据，塞一张假底图就能确定性复现。
    {
      widget.SeedBackdropForTest();
      const int drops0 = widget.backdropDropsForTest();
      const RECT rect0 = widget.backdropRectForTest();
      // 10 步 × (6,3) = 累计 +60px：足以越过旧判据的"中心距 > 40px"，且远小于合成背板的 200 DIP 余量
      for (int i = 0; i < 10; ++i) widget.DragBy(POINT{6, 3});
      const int drops = widget.backdropDropsForTest() - drops0;
      const bool still = widget.hasBackdropForTest();
      const RECT rect1 = widget.backdropRectForTest();
      // ⚠ 这里**刻意不判** `backdropMissFramesForTest()`：本探针不注入 CaptureService，
      //   渲染器拿不到背板（`if (capture_)`），断流计数在这个夹具里恒 0 ⇒ 会变成假绿断言。
      //   "作废次数"与"背板是否还在"都是**纯逻辑**判据，与渲染器读不读无关，这才有判别力。
      Check(L"KI-229：拖动 60px 不丢弃背板（修前每帧 geomChanged ⇒ 清空）", drops == 0,
            L"作废次数=" + std::to_wstring(drops) + L"（期望 0；非 0 即拖动路径里又有人清背板）");
      // ---- 2026-10-31：这条断言的**口径**更新（不是放宽，是换了被测语义）----
      //   旧写法要求"覆盖矩形逐值不变" —— 那是 **DDA 令牌时代**的前提：令牌覆盖区不随拖动变，
      //   所以不该重抓。D77（快照背板）之后这条前提不成立了：
      //     `FollowBackdrop` 的判据是"手里的背板是否仍覆盖 panel+24 DIP"，面板走出覆盖区
      //     就**异步补抓**（panel + 56 DIP）⇒ 矩形**本来就会变**，而且这是修过的正确行为
      //     （KI-229 的注释原文："改看真实覆盖后由面板走出已覆盖区触发补抓，节奏自然"）。
      //   真正要保证的是"补抓前后玻璃一直有底可用" ⇒ 断言改为：
      //     ① 背板仍在（still）；② 新矩形**仍完整覆盖当前面板 + 24 DIP**（= 不会让采样越界）。
      RECT need = widget.layout().panel;
      const int coverPad = mf::DipToPx(24, dpi);   // 与 FollowBackdrop 的判定余量同一口径
      InflateRect(&need, coverPad, coverPad);
      const bool coversNow = rect1.left <= need.left && rect1.top <= need.top &&
                             rect1.right >= need.right && rect1.bottom >= need.bottom;
      Check(L"KI-229：拖动后背板仍在、且仍完整覆盖当前面板（含 24 DIP 余量）",
            still && coversNow,
            L"仍在=" + std::to_wstring(still ? 1 : 0) + L" rect0=" + RectStr(rect0) +
                L" rect1=" + RectStr(rect1) + L" 需覆盖=" + RectStr(need));
      widget.DragBy(POINT{-60, -30});   // 拖回原处，保持后续断言的坐标基准
    }

    // ② 展开态拖动：面板跟着一起走，且仍完整可见（避让仍生效）
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    const RECT expBefore = widget.rect();
    widget.DragBy(POINT{-80, 40});
    const RECT expAfter = widget.rect();
    Check(L"展开态拖动：整体位移 (-80,40)",
          (expAfter.left - expBefore.left) == -80 && (expAfter.top - expBefore.top) == 40,
          L"expBefore=(" + std::to_wstring(expBefore.left) + L"," + std::to_wstring(expBefore.top) +
              L") expAfter=(" + std::to_wstring(expAfter.left) + L"," +
              std::to_wstring(expAfter.top) + L")");
    Check(L"展开态拖动后面板仍完整落在工作区内",
          widget.layout().panel.left >= mf::WorkAreaForPoint(POINT{expAfter.left, expAfter.top}).left &&
              widget.layout().panel.right <=
                  mf::WorkAreaForPoint(POINT{expAfter.left, expAfter.top}).right,
          L"panel=" + RectStr(widget.layout().panel));
    // 拖回原处，避免影响后面的定序截图坐标
    widget.DragBy(POINT{-40, -100});
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    // ③ 负向：位移为 0 不得改变位置（证明"拖动"不是无条件重排）
    const RECT zeroBefore = widget.rect();
    widget.DragBy(POINT{0, 0});
    const RECT zeroAfter = widget.rect();
    Check(L"位移为 0 时位置不变", zeroBefore.left == zeroAfter.left && zeroBefore.top == zeroAfter.top,
          L"");
    // ④ **真实消息路径**验证（SendInput/mouse_event 被附录 C 第 1 条禁止，故用 PostMessage
    //    把鼠标消息投递到**本进程自己的窗口**消息队列 —— 不经系统级注入，打不到别的程序）。
    //    覆盖 DragBy 覆盖不到的部分：按下/阈值判定/SetCapture/抬起时才切换展开。
    {
      widget.DragBy(POINT{-40, -100});
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const RECT beforeMsg = widget.rect();
      const POINT iconPt{widget.layout().icon.left + 4, widget.layout().icon.top + 4};

      auto lParamFor = [](POINT sc, HWND h) -> LPARAM {
        POINT c = sc;
        ScreenToClient(h, &c);
        return (LPARAM)(((unsigned short)(unsigned short)c.y << 16) | (unsigned short)c.x);
      };
      // ⚠ 探针线程**没有消息循环**：PostMessage 只是入队，没人 DispatchMessage，
      //   于是 WM_MOUSEMOVE/WM_LBUTTONUP 永远不执行 —— 首次实测 3 条断言全 FAIL
      //   （"越阈值后进入拖动"失败、位置不变、纯点击不展开），而程序化 DragBy 全过。
      //   修法：发完消息**就地泵几次**（PeekMessage + DispatchMessage）。
      //   仍然不注入系统级输入（SendInput/mouse_event 依旧不用，附录 C 第 1 条）。
      auto pump = [&](int ms) {
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < (DWORD)ms) {
          MSG m{};
          while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
          }
          Sleep(4);
        }
      };
      const HWND h = widget.hwnd();
      // ⚠ 2026-10-16（D53）按下**之前**先清一次输入队列：
      //   本段用的是**真实窗口 + 真实消息**，前序段落（同样 post 过鼠标消息）可能在队列里
      //   遗留一条坐标很远的 WM_MOUSEMOVE；它一旦落在"按下之后"，就会被算成"小步移动"
      //   之外的**大步** ⇒ "小步不判拖动"这条会假红（实测本段曾出现过 1 次假红，
      //   而同一次改动前后连跑三遍其余 227 条全绿 ⇒ 属于夹具时序问题，不是产品行为）。
      pump(10);
      // 按下（在图标块上）
      PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor(iconPt, h));
      pump(30);
      // 移动：先小步（不超过阈值），再大步越过阈值
      const int stepX = 2, stepY = 1;
      PostMessageW(h, WM_MOUSEMOVE, MK_LBUTTON,
                   lParamFor(POINT{iconPt.x + stepX, iconPt.y + stepY}, h));
      pump(20);
      const bool notDraggingYet = !widget.dragging();   // ≤阈值 → 仍未判定为拖动
      PostMessageW(h, WM_MOUSEMOVE, MK_LBUTTON,
                   lParamFor(POINT{iconPt.x + 60, iconPt.y + 30}, h));
      pump(30);
      const bool nowDragging = widget.dragging();
      PostMessageW(h, WM_MOUSEMOVE, MK_LBUTTON,
                   lParamFor(POINT{iconPt.x + 90, iconPt.y + 45}, h));
      pump(30);
      PostMessageW(h, WM_LBUTTONUP, 0, lParamFor(POINT{iconPt.x + 90, iconPt.y + 45}, h));
      pump(60);
      const RECT afterMsg = widget.rect();
      // ⚠ 2026-10-16（D53）：补证据串 —— 原先传空串，一旦假红根本看不出"差多少、
      //   阈值是多少、是不是被真实鼠标消息打断"。本项目对"无证据的断言"已多次留痕。
      Check(L"真实消息路径：小步不判拖动（阈值生效）", notDraggingYet,
            L"小步=(" + std::to_wstring(stepX) + L"," + std::to_wstring(stepY) + L") 系统拖动阈值=" +
                std::to_wstring((std::max)((int)GetSystemMetrics(SM_CXDRAG),
                                           (int)GetSystemMetrics(SM_CYDRAG))) +
                L"px 实测 dragging=" + std::to_wstring(notDraggingYet ? 0 : 1) +
                L"（=1 说明这条小步被判成了拖动：陈旧队列消息或**真实鼠标**移过窗口）");
      Check(L"真实消息路径：越阈值后进入拖动", nowDragging, L"");
      Check(L"真实消息路径：拖动后位置改变", afterMsg.left != beforeMsg.left ||
            afterMsg.top != beforeMsg.top,
            L"before=(" + std::to_wstring(beforeMsg.left) + L"," + std::to_wstring(beforeMsg.top) +
                L") after=(" + std::to_wstring(afterMsg.left) + L"," +
                std::to_wstring(afterMsg.top) + L")");
      Check(L"真实消息路径：拖动后不触发展开（仍是收起态）", !widget.expanded(), L"expanded=0");

      // ⑤ 负向：纯点击（不移动）必须仍然能展开 —— 证明"阈值"没把点击功能吃掉
      //   ⚠ 必须用**当前**布局重算图标块坐标：上面拖动过，窗口已经不在原处，
      //     用旧坐标点击会点到窗外（首次实测就是这么 FAIL 的 —— 探针自己的 bug，
      //     但也说明"拖动后马上点旧位置会点空"这个体验问题是真实的）。
      const POINT iconNow{widget.layout().icon.left + 4, widget.layout().icon.top + 4};
      const bool expBeforeClick = widget.expanded();
      PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor(iconNow, h));
      pump(30);
      PostMessageW(h, WM_LBUTTONUP, 0, lParamFor(iconNow, h));
      pump(60);
      Check(L"纯点击仍能切换展开（阈值没吃掉点击）", widget.expanded() != expBeforeClick,
            std::wstring(L"expanded=") + (widget.expanded() ? L"1" : L"0"));
      // ⑥ 体验回归：拖动后点"新位置"的图标块也必须能展开（实时命中，不能用陈旧坐标）
      //   ⚠ KI-187（2026-10-18）：⑤ 一旦真的展开，本段就处在**展开态**，而展开态点任何内部位置
      //     **都不收起**（用户口径）⇒ "再点一下切换"这个前提不成立。先收回收起态再点，
      //     测的仍是"拖动后命中的是实时坐标"。
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const POINT iconAfter{widget.layout().icon.left + 4, widget.layout().icon.top + 4};
      const bool exp2 = widget.expanded();
      PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor(iconAfter, h));
      pump(30);
      PostMessageW(h, WM_LBUTTONUP, 0, lParamFor(iconAfter, h));
      pump(60);
      Check(L"拖动后点新位置仍能切换展开（收起态起手）", widget.expanded() != exp2,
            std::wstring(L"点击前=") + (exp2 ? L"1" : L"0") + L" 点击后=" +
                (widget.expanded() ? L"1" : L"0"));
      // 收回去，保持后续截图状态干净
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

      // ---- 2026-10-31（用户：「点击要一次就中，不要点两次」）：本轮三条改动各一条断言 ----
      // ① 投影边距那圈不再是死区：收起态点"内容之外、窗口之内"也必须算点中块。
      //    （修前 HitTestPart 只认 layout_.widget ⇒ 那圈 10~12 DIP 的像素**收鼠标但没人理**。）
      {
        widget.SetShadowMarginDip(12);   // 内部会重排 ⇒ 窗口 = 内容包围盒 + 四周 12 DIP
        // ⚠ 取点必须在**内容盒之外**：`layout_.widget` 是"块 ∪ 标签"的正方形（95×95），
        //   块右侧那 4px 仍在它内部 —— 用它取点测不到"边距扩进命中区"这条改动
        //   （第一次写成 blk.right + 4，破坏实验下仍报 OK，等于断言没触达被测机制）。
        const RECT box = widget.layout().widget;
        const POINT ring{box.right + 4, (box.top + box.bottom) / 2};
        const RECT win = widget.rect();
        const bool inWin = ring.x >= win.left && ring.x < win.right && ring.y >= win.top &&
                           ring.y < win.bottom;
        const mf::FolderWindow::HitPart hpRing = widget.HitTestPart(ring);
        widget.SetShadowMarginDip(0);    // 立刻复原，别影响后面的"窗口 == 包围盒"断言
        Check(L"点击灵敏度：投影边距内（内容之外）也算命中块",
              inWin && hpRing == mf::FolderWindow::HitPart::IconTile,
              L"点=(" + std::to_wstring(ring.x) + L"," + std::to_wstring(ring.y) + L") 窗口=" +
                  RectStr(win) + L" 命中=" + std::to_wstring(static_cast<int>(hpRing)) +
                  L"（3 = IconTile；修前这里是 0 = 无反应）");
      }
      // ② 动画期"再点一下块" = 立即反向（不必等动画结束、不必点第二次）
      {
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        Sleep(400);                       // 越过 350ms 双击保护窗口（上一段刚切换过展开态）
        widget.SetExpanded(true);         // 开始展开：点火消息留在队列里，**不 pump**
        widget.TickAnimation();           // 手动推进一帧 ⇒ running 且 p > 0
        const bool midAnim = widget.animating();
        const RECT blk = widget.layout().collapsedIconRect;
        const POINT c{blk.left + (blk.right - blk.left) / 2, blk.top + (blk.bottom - blk.top) / 2};
        // ⚠ 必须用 SendMessage（同线程 = 直接进 WndProc），**不能 pump**：
        //   `kAnimKickMsg` 会执行 `RunAnimationFrameLoop()` 并**阻塞跑完整段动画**
        //   ⇒ 一旦先 pump，这条点击要到动画结束才被处理，测的就变成"静止态点内部"（按用户口径
        //   内部不收起）—— 断言会假红，而且测的不是"动画期"。
        SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor(c, h));
        SendMessageW(h, WM_LBUTTONUP, 0, lParamFor(c, h));
        const bool reversedNow = !widget.expanded();
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        pump(20);                          // 清掉队列里残留的点火消息
        Check(L"动画期点块 → 立即反向（展开中再点一下 = 收起）", midAnim && reversedNow,
              L"动画中=" + std::to_wstring(midAnim ? 1 : 0) + L" 反向生效=" +
                  std::to_wstring(reversedNow ? 1 : 0) +
                  L"（修前：动画期命中只返回 Panel ⇒ 这一击完全静默）");
      }
      // ③ 拖动跟手：几何未变时**跳过内容重绘**（只 SetWindowPos 平移窗口）
      //   为什么必须有这条：这条优化只写在代码注释里就等于没做 —— 判据要能抓住
      //   "判据写错/被背板守卫挡住/根本没走到分支"这三种失效。
      {
        widget.ClearBackdropForTest();     // 无背板 ⇒ 玻璃内容与屏幕位置无关，可以只移
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        widget.RelayoutAndRedraw();        // 出一帧，建立 drawn* 缓存
        const int skip0 = widget.dragSkipRedrawCountForTest();
        const int commit0 = (int)widget.frameCount();
        widget.RelayoutAndRedraw(true);    // 几何完全相同 + 允许跳过 ⇒ 应命中
        const int skip1 = widget.dragSkipRedrawCountForTest();
        const int commit1 = (int)widget.frameCount();
        Check(L"拖动跟手：几何未变时跳过内容重绘（skip +1、帧数不增）",
              skip1 == skip0 + 1 && commit1 == commit0,
              L"skip " + std::to_wstring(skip0) + L"→" + std::to_wstring(skip1) + L" 已提交帧 " +
                  std::to_wstring(commit0) + L"→" + std::to_wstring(commit1));
      }
    }
    (void)anchorBefore;
  }

  // ================= ⑥-b B4i · 桌面网格吸附（验收 A25，**接线层**） =================
  // 为什么单独一节、且必须走真实拖动路径：
  //   门禁 0 双向证明（docs/evidence/B4i-gate-proof-*.log）实测抓到一个真实盲区 ——
  //   把产品里"松手时吸附"那一行删掉后，**上面所有拖动断言仍然全绿**（它们只测"位置变了没有"，
  //   不测"是否落在格点上"）。属 KI-088 同族第八次（断言没触达被测机制）。
  //   ⇒ 本节用**真实消息路径**（WM_LBUTTONDOWN/MOUSEMOVE/LBUTTONUP + 就地泵）驱动一次拖动，
  //     然后断言"松手后的锚点落在格点上"，并与产品吸附函数的结果**逐值对照**
  //     （两者不一致 ⇒ 接线没接上，而不是数学算错）。
  Row(L"\n## B4i 桌面网格吸附（接线层：真实消息路径拖动 → 松手落点必须是格点）");
  {
    widget.SetGrid(mf::GridSpec{3, 3});
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    int stepX = 0, stepY = 0; bool fromShell = false;
    widget.GridStepForTest(&stepX, &stepY, &fromShell);
    Row(L"     实测格步长=" + std::to_wstring(stepX) + L"x" + std::to_wstring(stepY) +
        L"  fromShell=" + (fromShell ? L"1（LVM_GETITEMSPACING）" : L"0（回退常量）"));
    Check(L"格步长有效（> 0）", stepX > 0 && stepY > 0,
          L"step=" + std::to_wstring(stepX) + L"x" + std::to_wstring(stepY));

    const RECT wa = mf::WorkAreaForPoint(POINT{0, 0});
    // B4j：与产品同一口径 —— 收起态真实边长（96 注入 ⇒ == DipToPx(96,dpi)，断言不变）
    const int iconPx = widget.CollapsedSizeForTest(nullptr, nullptr);
    const HWND h = widget.hwnd();

    auto lParamFor2 = [](POINT sc, HWND hw) -> LPARAM {
      POINT c = sc;
      ScreenToClient(hw, &c);
      return (LPARAM)(((unsigned short)(unsigned short)c.y << 16) | (unsigned short)c.x);
    };
    auto pump2 = [&](int ms) {
      const DWORD t0 = GetTickCount();
      while (GetTickCount() - t0 < (DWORD)ms) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(4);
      }
    };

    // 起点：图标块（实时坐标）
    const POINT iconPt{widget.layout().icon.left + 4, widget.layout().icon.top + 4};
    PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor2(iconPt, h));
    pump2(30);
    // 拖一段**故意不是格点整数倍**的位移（137, 211），这样"吸附"与"不吸附"结果必然不同
    const POINT midPt{iconPt.x + 137, iconPt.y + 211};
    PostMessageW(h, WM_MOUSEMOVE, MK_LBUTTON, lParamFor2(midPt, h));
    pump2(40);
    // 松手前先记下"拖动中的自由位置"（应当是**非格点**，证明拖动阶段确实没吸附）
    const POINT duringDrag = widget.hasAnchorForTest() ? widget.anchorForTest() : POINT{0, 0};
    // 用产品的吸附函数算出"松手后应该在哪"（同一时刻的同一输入）
    const POINT expect = widget.SnapForTest(duringDrag);

    PostMessageW(h, WM_LBUTTONUP, 0, lParamFor2(midPt, h));
    pump2(80);

    const POINT after = widget.hasAnchorForTest() ? widget.anchorForTest() : POINT{-1, -1};
    const bool onGrid = (after.x >= 0) && ((after.x - wa.left) % stepX == 0) &&
                        ((after.y - wa.top) % stepY == 0);
    Check(L"拖动中自由跟手（未吸附，位置不是格点）",
          !(((duringDrag.x - wa.left) % stepX == 0) && ((duringDrag.y - wa.top) % stepY == 0)),
          L"拖动中=(" + std::to_wstring(duringDrag.x) + L"," + std::to_wstring(duringDrag.y) + L")");
    Check(L"松手后锚点落在格点上（误差 0px）", onGrid,
          L"落点=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L") step=" +
              std::to_wstring(stepX) + L"x" + std::to_wstring(stepY) + L" 工作区原点=(" +
              std::to_wstring(wa.left) + L"," + std::to_wstring(wa.top) + L")");
    Check(L"松手落点 == 产品吸附函数的结果（接线已接上）",
          after.x == expect.x && after.y == expect.y,
          L"实际=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L") 期望=(" +
              std::to_wstring(expect.x) + L"," + std::to_wstring(expect.y) + L")");
    Check(L"吸附后图标仍完整可见（不越工作区）",
          after.x >= wa.left && after.y >= wa.top && after.x + iconPx <= wa.right &&
              after.y + iconPx <= wa.bottom,
          L"icon=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L")+" +
              std::to_wstring(iconPx) + L" work=" + RectStr(wa));
    // 负向：吸附**不得**把位置留在拖动中的那个非格点上（否则等于没吸附）
    Check(L"吸附确实移动了位置（不是原样留在拖动落点）",
          !(after.x == duringDrag.x && after.y == duringDrag.y),
          L"拖动中=(" + std::to_wstring(duringDrag.x) + L"," + std::to_wstring(duringDrag.y) +
              L") 吸附后=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L")");
    // 幂等：已在格点上时再吸附一次必须**不动**（否则拖动会在格点间抖动）
    {
      const POINT again = widget.SnapForTest(after);
      Check(L"吸附幂等（已在格点上再吸附不动）", again.x == after.x && again.y == after.y,
            L"再吸附=(" + std::to_wstring(again.x) + L"," + std::to_wstring(again.y) + L")");
    }

    // ---- S7：吸附前后定序截图 ----
    //  ⚠⚠ 夹具教训（当场抓到，同族第九次）：第一版用 `RenderToSurface` 渲染两张——
    //    **两张 PNG 的 sha256 完全相同**。原因：RenderToSurface 渲染的是**挂件内容**
    //    （收起态 = 96×96 图标块），**与窗口在桌面上的位置无关** ⇒ "吸附前后"在画面上
    //    没有任何区别。拿同一张图冒充前后对比 = 假证据（门禁假绿同族）。
    //  ⇒ 修法：改用桌面复制抓**桌面区域**（含壁纸/周边）——
    //    挂件在区域内的**相对位置**才体现"吸附前 vs 吸附后"。
    //  ⚠⚠ 第二次踩坑（B4j，2026-10-15）：ShotCapture.h 明文警告——**反复 Init/Shutdown
    //    DXGI duplication 会拿到全 0 空帧**（B1 复检实测）。CaptureRegionToPng 每次新建
    //    一个 duplication，且 AcquireNextFrame 拿到**无内容初始帧**也算"成功" ⇒
    //    两张"图"都是 010101/020202 的黑噪声，逐字节竟然还相同（编码器行为一致）。
    //    像素实证：mean RGB ≈ 6.5、颜色 29 种全是 01/02/03 灰阶 —— 典型空帧特征。
    //  ⇒ 修法（照头文件指引）：**本段自己持有一个常驻 DxgiCapture**，连续抓两帧；
    //    并加"内容非空"校验（色彩过少的帧重抓），杜绝空帧冒充证据。
    {
      const int rl = std::min(duringDrag.x, after.x) - 60;
      const int rt = std::min(duringDrag.y, after.y) - 60;
      const int rr = std::max(duringDrag.x, after.x) + iconPx + 60;
      const int rb = std::max(duringDrag.y, after.y) + iconPx + 60;
      const RECT region{rl, rt, rr, rb};

      mf::DxgiCapture cap;
      const bool capOk = cap.Init();
      Check(L"S7 桌面复制初始化（常驻 duplication）", capOk, L"");

      // ⚠⚠ 第三次踩坑（B4j，2026-10-15 第二天定位）：内容校验过了、两张帧仍逐位相同。
      //   根因（与 ProbeShots 的 B1-shot-01 教训同族）：挂件 z 序在**所有普通窗口之下**，
      //   本机桌面被真实窗口铺满 ⇒ 抓帧区域里挂件**根本不可见**，抓到的是覆盖窗口的像素；
      //   移动挂件当然不改变画面 ⇒ 两帧相同不是"夹具坏"，是"被测对象不在画面里"。
      //   修法（照 ProbeShots 先例）：抓帧期间把挂件**临时置顶**（HWND_TOPMOST，只动本进程
      //   自己的窗口，合规），抓完立即恢复 NOTOPMOST。
      SetWindowPos(widget.hwnd(), HWND_TOPMOST, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      Sleep(250);

      // 内容校验：区域内至少要有一批"非近黑"像素（挂件是深色玻璃但壁纸/图标有亮色）。
      auto frameIsUsable = [](const std::vector<unsigned char>& bgra) -> bool {
        int bright = 0;
        const int n = (int)(bgra.size() / 4);
        for (int i = 0; i < n; i += 7) {           // 隔 7 个像素采样
          const unsigned char* p = bgra.data() + (size_t)i * 4;
          if (p[0] + p[1] + p[2] > 45) ++bright;   // >15 均值 = 不是黑噪声
        }
        return bright > 30;
      };

      auto grabWithNudge = [&](const POINT& /*anchor*/, std::vector<unsigned char>* out,
                               int* ow, int* oh) -> bool {
        if (!capOk) return false;
        for (int i = 0; i < 10; ++i) {
          mf::DxgiCapture::NudgeWindow(widget.hwnd());   // 驱动一帧合成
          if (cap.CaptureBgra(region, out, ow, oh) && frameIsUsable(*out)) return true;
        }
        return false;
      };

      // ① 吸附前：把挂件摆回拖动中的自由位置（走产品路径 DragBy）
      // B4k：位移基准 = 锚点（标签使 win.left ≠ anchor.left）
      {
        const POINT a = widget.anchorForTest();
        widget.DragBy(POINT{duringDrag.x - a.x, duringDrag.y - a.y});
      }
      std::vector<unsigned char> b1; int w1 = 0, h1 = 0;
      const bool ok1 = grabWithNudge(duringDrag, &b1, &w1, &h1);

      // ② 吸附后：走产品吸附路径（与松手完全一致）
      const POINT snapped = widget.SnapForTest(duringDrag);
      {
        const POINT a = widget.anchorForTest();
        widget.DragBy(POINT{snapped.x - a.x, snapped.y - a.y});
      }
      std::vector<unsigned char> b2; int w2 = 0, h2 = 0;
      const bool ok2 = grabWithNudge(snapped, &b2, &w2, &h2);

      Check(L"吸附前抓帧（内容非空）", ok1, L"size=" + std::to_wstring(b1.size()));
      Check(L"吸附后抓帧（内容非空）", ok2, L"size=" + std::to_wstring(b2.size()));
      if (ok1 && ok2) {
        const std::wstring png1 = dir + L"\\snap-01-吸附前(拖动中自由位置).png";
        const std::wstring png2 = dir + L"\\snap-02-吸附后(落在格点).png";
        std::wstring e1, e2;
        const bool p1 = mf::WriteBgraToPng(b1, w1, h1, png1, &e1);
        const bool p2 = mf::WriteBgraToPng(b2, w2, h2, png2, &e2);
        Check(L"吸附前截图落盘", p1, p1 ? png1 : (L"失败: " + e1));
        Check(L"吸附后截图落盘", p2, p2 ? png2 : (L"失败: " + e2));
        if (p1 && p2) {
          // 反"假证据"断言：两张图**必须不同**（否则又是同一张图冒充前后对比）
          long long diff = 0;
          const long long n = std::min(b1.size(), b2.size());
          for (long long i = 0; i < n; ++i) { if (b1[(size_t)i] != b2[(size_t)i]) ++diff; }
          // 2026-10-22 19:02：挂件已改回**顶层 owned 窗口**（owner=Progman，落在图标之上），
          //   原先"挂载到 WorkerW 后抓帧拿不到 ⇒ 如实 SKIP"的豁免**随之撤销**：
          //   抓帧期间会临时 HWND_TOPMOST（对 WorkerW 子窗口无效，对顶层窗才生效），
          //   现在这条取证应当**拍得到**挂件 ⇒ diff==0 一律按失败判，不再 SKIP。
          //   （保留 SKIP 等于让这条断言永久失效，KI-092 同族。）
          Check(L"吸附前后两张截图确实不同（反假证据）", diff > 0,
                L"差异字节=" + std::to_wstring(diff) + L"/" + std::to_wstring(n));
        }
      }
      // 恢复 z 序（抓帧期间的置顶只服务于成像，见上）
      SetWindowPos(widget.hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      Sleep(150);
    }
  }

  // ================= ⑥-c 展开方向自动翻转（用户试用当场发现"不翻转"） =================
  Row(L"\n## 展开方向自动翻转（设计-v4 §3 规则③ / D1）");
  {
    // 复位
    widget.SetGrid(mf::GridSpec{3, 3});
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    RECT wa = mf::WorkAreaForPoint(POINT{0, 0});
    // B4j：与产品同一口径 —— 收起态真实边长（B4k：指**吸附格口**，锚点基准）
    const int iconPx = widget.CollapsedSizeForTest(nullptr, nullptr);
    // B4k：DragBy 的位移基准是**锚点**（lastPos_），不是窗口矩形 ——
    //   标签使 win.left ≠ anchor.left（标签带比块宽，居中外扩），用窗口矩形换算
    //   位移会把锚点多推 (win.w - block)/2（实测：贴右锚点 1800 ≠ 期望 1796）。
    auto anchorNow = [&]() -> POINT { return widget.anchorForTest(); };
    auto dragAnchorTo = [&](int tx, int ty) {
      const POINT a = anchorNow();
      widget.DragBy(POINT{tx - a.x, ty - a.y});
    };

    // ① 居中放大（D29）：把挂件拖到工作区**中部**，展开后
    //   面板中心必须 ≈ 块中心（这是"像手机打开 App 那样对称放大"的核心判据）。
    //   ⚠ 旧版这三段验的是"贴底翻转为向上 / 顶部向下 / 贴右右对齐"——
    //     方向与翻转概念已整体删除（布局引擎不再有 dir/flip），故一并替换为居中判据。
    {
      const int tx = wa.left + 300;
      const int ty = wa.top + 300;
      dragAnchorTo(tx, ty);
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const auto& lay = widget.layout();
      const double bcx = (lay.collapsedIconRect.left + lay.collapsedIconRect.right) / 2.0;
      const double bcy = (lay.collapsedIconRect.top + lay.collapsedIconRect.bottom) / 2.0;
      const double pcx = (lay.panel.left + lay.panel.right) / 2.0;
      const double pcy = (lay.panel.top + lay.panel.bottom) / 2.0;
      Check(L"居中放大（真窗口）：面板中心 ≈ 块中心（X，±1px）", std::abs(pcx - bcx) <= 1.0,
            L"块中心x=" + std::to_wstring((int)bcx) + L" 面板中心x=" + std::to_wstring((int)pcx));
      Check(L"居中放大（真窗口）：面板中心 ≈ 块中心（Y，±1px）", std::abs(pcy - bcy) <= 1.0,
            L"块中心y=" + std::to_wstring((int)bcy) + L" 面板中心y=" + std::to_wstring((int)pcy));
      Check(L"居中放大（真窗口）：面板完整可见", lay.fullyVisible, L"panel=" + RectStr(lay.panel));
      // 展开态窗口必须 == 展开包围盒（渲染原点一致）
      const RECT wr = widget.rect();
      Check(L"居中放大（真窗口）：窗口 == 展开包围盒",
            wr.left == lay.widget.left && wr.top == lay.widget.top &&
                (wr.right - wr.left) == (lay.widget.right - lay.widget.left) &&
                (wr.bottom - wr.top) == (lay.widget.bottom - lay.widget.top),
            L"win=" + RectStr(wr) + L" widget=" + RectStr(lay.widget));
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }
    // ② 贴左下角 ⇒ 居中必然被边界 clamp（用户已确认接受的 B′：从角落向外长大），
    //   但**必须仍完整可见**——这是"边界概念"的底线。
    {
      dragAnchorTo(wa.left, wa.bottom - iconPx);
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const auto& lay = widget.layout();
      Check(L"贴左下角展开：面板完整可见（居中退化后 clamp 生效）", lay.fullyVisible,
            L"panel=" + RectStr(lay.panel) + L" work=" + RectStr(wa));
      const bool anyClamp = lay.clampedL || lay.clampedT || lay.clampedR || lay.clampedB;
      Check(L"贴左下角展开：确实触发了 clamp", anyClamp,
            L"clamp(LTRB)=" + std::wstring(lay.clampedL ? L"1" : L"0") +
                (lay.clampedT ? L"1" : L"0") + (lay.clampedR ? L"1" : L"0") +
                (lay.clampedB ? L"1" : L"0"));
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }

    // ④ **拖出屏幕边界**必须被夹住（用户试用实测：图标可以拖到屏幕外 → "没有屏幕边界概念"）
    {
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      RECT workNow = mf::WorkAreaForPoint(POINT{0, 0});
      // 朝"右下方远远超出"拖：锚点应被夹到 工作区右下角 - 图标尺寸
      widget.DragBy(POINT{9999, 9999});
      // B4k：夹取语义是**锚点**（格口）贴边；窗口矩形含标签外扩，右缘 ≠ 工作区右缘
      const POINT a = widget.anchorForTest();
      const int iconQ = widget.CollapsedSizeForTest(nullptr, nullptr);
      Check(L"拖出右下边界被夹住（锚点完整可见）",
            a.x >= workNow.left && a.y >= workNow.top &&
                a.x + iconQ <= workNow.right && a.y + iconQ <= workNow.bottom,
            L"anchor=(" + std::to_wstring(a.x) + L"," + std::to_wstring(a.y) + L")+" +
                std::to_wstring(iconQ) + L" work=" + RectStr(workNow));
      // 精确到像素：锚点右上限 = 工作区右缘 - 格口边长
      Check(L"右下夹取精确贴边（锚点右/下缘 == 工作区右/下缘）",
            a.x + iconQ == workNow.right && a.y + iconQ == workNow.bottom,
            L"anchor.right=" + std::to_wstring(a.x + iconQ) + L" work.right=" +
                std::to_wstring(workNow.right) + L" anchor.bottom=" +
                std::to_wstring(a.y + iconQ) + L" work.bottom=" +
                std::to_wstring(workNow.bottom));
      // 朝"左上方远远超出"拖
      widget.DragBy(POINT{-9999, -9999});
      const POINT aLT = widget.anchorForTest();
      Check(L"拖出左上边界被夹住（锚点）",
            aLT.x >= workNow.left && aLT.y >= workNow.top,
            L"anchor=(" + std::to_wstring(aLT.x) + L"," + std::to_wstring(aLT.y) + L")");
      // 夹住之后展开：面板必须完整可见（这是"边界概念"的最终目的）
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const auto& lay = widget.layout();
      Check(L"贴左上角展开后面板完整可见",
            lay.panel.left >= workNow.left && lay.panel.top >= workNow.top &&
                lay.panel.right <= workNow.right && lay.panel.bottom <= workNow.bottom,
            L"panel=" + RectStr(lay.panel));
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }

    // 复位到中部，避免影响后面的定序截图（B4k：基准 = 锚点）
    {
      const POINT a = widget.anchorForTest();
      widget.DragBy(POINT{wa.left + 200 - a.x, wa.top + 200 - a.y});
    }
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  }

  // ================= ⑥-d 复检新增：状态变更必须重排（3 个真实缺陷的回归） =================
  Row(L"\n## 复检：状态变更重排 + 面板外点击收起");
  {
    // 复位到收起态 + 中部
    RECT wa0 = mf::WorkAreaForPoint(POINT{0, 0});
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    // ---- 缺陷 A：`SetItems` 不重排 ⇒ 空态↔有内容 尺寸不刷新 ----
    //   历史实证：Create() 时 items_ 为空 → 走空态分支 → 窗口建成 280×300 而非 96×96。
    //   本断言把"SetItems 之后窗口必须按新条目数重算"钉死。
    {
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      // 先清空 → 空态包围盒（面板 224×136）
      widget.SetItems({});
      const RECT rEmpty = widget.rect();
      const auto& lEmpty = widget.layout();
      Check(L"SetItems({}) 立即重排：layout 进入空态", lEmpty.empty,
            std::wstring(L"empty=") + (lEmpty.empty ? L"1" : L"0"));
      Check(L"SetItems({}) 立即重排：窗口尺寸 == 空态包围盒",
            (rEmpty.right - rEmpty.left) == (lEmpty.widget.right - lEmpty.widget.left) &&
                (rEmpty.bottom - rEmpty.top) == (lEmpty.widget.bottom - lEmpty.widget.top),
            L"win=" + RectStr(rEmpty) + L" widget=" + RectStr(lEmpty.widget));
      // 再喂回 21 项 @5×4（2 页）→ 必须重排到 5×4 包围盒
      {
        std::vector<mf::FolderWindow::Item> many;
        for (int i = 0; i < 21; ++i) {
          mf::FolderWindow::Item it;
          it.name = L"条目 " + std::to_wstring(i);
          it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
          many.push_back(it);
        }
        widget.SetGrid(mf::GridSpec{5, 4});
        widget.SetItems(std::move(many));
      }
      const RECT r21 = widget.rect();
      const auto& l21 = widget.layout();
      Check(L"SetItems(21) 立即重排：非空态且 pageCount=2", !l21.empty && l21.pageCount == 2,
            L"empty=" + std::to_wstring(l21.empty ? 1 : 0) + L" pageCount=" +
                std::to_wstring(l21.pageCount));
      Check(L"SetItems(21) 立即重排：窗口尺寸 == 新包围盒（且比空态大）",
            (r21.right - r21.left) == (l21.widget.right - l21.widget.left) &&
                (r21.right - r21.left) > (rEmpty.right - rEmpty.left),
            L"空态宽=" + std::to_wstring(rEmpty.right - rEmpty.left) + L" 21项宽=" +
                std::to_wstring(r21.right - r21.left));
    }

    // ---- 缺陷 B：`SetGrid` 不重排 ⇒ 网格切换后窗口尺寸/命中表还是旧的 ----
    {
      widget.SetGrid(mf::GridSpec{3, 3});
      const RECT r33 = widget.rect();
      const auto& l33 = widget.layout();
      Check(L"SetGrid(3x3) 立即重排：窗口尺寸 == 3×3 包围盒",
            (r33.right - r33.left) == (l33.widget.right - l33.widget.left) &&
                (r33.bottom - r33.top) == (l33.widget.bottom - l33.widget.top),
            L"win=" + RectStr(r33) + L" widget=" + RectStr(l33.widget));
      // D32 方形口径：面板 = 2M + 3S 的正方形；这里只验"SetGrid 后确实重排到了新的 3×3 尺寸"。
      // D36：M 的参考量改为"内容块高"（见上方同名注释）。
      const int gGap = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kContentNameGapDip, dpi);
      const int gLine = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kContentNameLineDip, dpi);
      const int gContent = pxBlock + gGap + gLine;
      const int gRef = (gContent < pxStepSq) ? gContent : pxStepSq;
      const int needG = (pxStepSq - gRef + 1) / 2;                          // D36：边距 == 内容居中偏移
      int padPxG = needG;
      const int minG = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kPadMinDip, dpi);
      if (padPxG < minG) padPxG = minG;
      const int mg = padPxG;
      const int expW33 = 2 * mg + 3 * pxStepSq;
      const int expH33 = expW33;
      Check(L"SetGrid(3x3) 立即重排：面板 = 2×留白 + 3×格边长（D32 方形）",
            (l33.panel.right - l33.panel.left) == expW33 &&
                (l33.panel.bottom - l33.panel.top) == expH33,
            L"panel=" + RectStr(l33.panel) + L" 期望=" + std::to_wstring(expW33) + L"x" +
                std::to_wstring(expH33));
      // 切到 4×4 必须真的变大（证明不是"没变所以没重排"这种假绿）
      widget.SetGrid(mf::GridSpec{4, 4});
      const RECT r44 = widget.rect();
      Check(L"SetGrid(4x4) 立即重排：窗口变宽",
            (r44.right - r44.left) > (r33.right - r33.left),
            L"3x3宽=" + std::to_wstring(r33.right - r33.left) + L" 4x4宽=" +
                std::to_wstring(r44.right - r44.left));
      widget.SetGrid(mf::GridSpec{3, 3});
    }

    // ---- 缺陷 C（**已随 D29 删除**）：原"展开方向硬编码 Down ⇒ right 契约不可达" ----
    //   方向概念已整体作废（面板改为以块中心对称放大），该缺陷对象不复存在；
    //   它的**回归价值**已由"居中放大"的断言承接（见上方 ①/② 与 --test-layout §④）。

    // ---- 缺陷 D：面板外点击收起（设计-v4 §7.6）此前**完全没实现** ----
    //   契约给两条路：SetCapture 或 WM_ACTIVATE/WM_KILLFOCUS（不用全局钩子）。
    //   ⚠⚠ 2026-10-14 **第二次**修正（第一次修完用户实测仍然"点别处不收起"）：
    //     首版断言用 PostMessage **直接投递** WM_ACTIVATE/WM_KILLFOCUS 就宣告通过 ——
    //     那是**假绿的夹具**：它绕过了 Windows 真实的激活状态机，验的是"我的 handler 会不会收起"，
    //     而不是"真机上这条交互会不会发生"。用户日志铁证推翻了它：
    //       · 挂件是 WS_EX_NOACTIVATE，点图标展开时窗口**并未被激活**；
    //       · "摘掉 NOACTIVATE 样式" ≠ "变成激活态" ⇒ WA_INACTIVE 根本不产生；
    //       · 试用期间 10 次收起**每次前面都有一次面板内点击**，且"失去键盘焦点"为 0 次
    //         （键盘也因此全程失效）。
    //     ⇒ 现在的判据改为检查**真实前置条件**：展开后必须"要么真的激活、要么持有捕获"，
    //       二者必有其一，否则"面板外点击"在真机上不可能发生（这才是可被反证的断言）。
    {
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

      const HWND h = widget.hwnd();
      // ★ 决定性断言：真实前置条件必须成立（旧假绿夹具验不到这一条）
      const bool reallyActive = (GetForegroundWindow() == h) || (GetActiveWindow() == h);
      const bool holdsCapture = (GetCapture() == h);
      Check(L"展开后交互前置条件成立（真激活 或 持有捕获）",
            reallyActive || holdsCapture,
            std::wstring(L"真激活=") + (reallyActive ? L"1" : L"0") + L" 持有捕获=" +
                (holdsCapture ? L"1" : L"0") + L"（两者皆 0 ⇒ 面板外点击在真机上不可能生效）");

      // 抓取当前真实状态，供报告留档（人工可复核）
      Row(L"     实测：hwnd=" + std::to_wstring((uintptr_t)h) + L" fg=" +
          std::to_wstring((uintptr_t)GetForegroundWindow()) + L" capture=" +
          std::to_wstring((uintptr_t)GetCapture()));

      // ① 失去键盘焦点 → **不得**收起（2026-10-15 P0 修复后的新契约）
      //   旧断言期望"失去焦点 ⇒ 收起"，而正是这条逻辑让用户的面板闪一下就消失：
      //   本窗口是桌面常驻挂件，展开时的前台申请会被系统回滚，随之送来的
      //   WM_KILLFOCUS / WA_INACTIVE 表达的是"我们没被真正激活"，
      //   **不是**"用户点了窗外" ⇒ 拿它当收起信号必然误触发（用户上报的现象）。
      //   新契约：收起只认 SetCapture 那条路（见 ③），本条改为**反向断言**。
      const bool wasExpanded = widget.expanded();
      PostMessageW(h, WM_KILLFOCUS, 0, 0);
      {
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < 60) {
          MSG m{};
          while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
          Sleep(4);
        }
      }
      Check(L"面板外点击收起：WM_KILLFOCUS **不**收起（失去焦点不是「点了窗外」的证据）",
            wasExpanded && widget.expanded(),
            std::wstring(L"expanded=") + (widget.expanded() ? L"1" : L"0") + L"（应保持 1）");

      // ② 失活（WA_INACTIVE）→ **不得**收起（同上；这是用户上报 P0 的直接触发路径）
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const bool exp2 = widget.expanded();
      PostMessageW(h, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, 0), 0);
      {
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < 60) {
          MSG m{};
          while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
          Sleep(4);
        }
      }
      Check(L"面板外点击收起：WM_ACTIVATE(WA_INACTIVE) **不**收起（修 P0：展开后被系统回滚误判）",
            exp2 && widget.expanded(),
            std::wstring(L"expanded=") + (widget.expanded() ? L"1" : L"0") + L"（应保持 1）");

      // ③ ★ 捕获转移（契约第 1 条路 SetCapture）—— **不依赖激活状态**，
      //    这正是"展开后直接点别处"在**激活被拒**时唯一可靠的通路。
      //    ⚠ 兜底路径只在真实激活被系统拒绝时才自然生效（后台进程/前台锁）；
      //      探针里激活通常成功，所以必须用测试钩子**确定性地**装进该状态，
      //      否则这条分支会变成"写了但永远测不到"的死代码。
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      // 装上兜底 ⇒ 必须真的持有捕获（这一步本身就断言了 SyncCapture 生效）
      widget.SetCaptureFallbackForTest(true);
      const bool exp3 = widget.expanded();
      const bool hadCapture = (GetCapture() == h);
      Check(L"兜底模式：确实持有鼠标捕获", hadCapture,
            std::wstring(L"GetCapture()==hwnd? ") + (hadCapture ? L"是" : L"否"));

      // 模拟"点到窗外"：把捕获交给别的窗口 ⇒ 我们收到 WM_CAPTURECHANGED
      static HWND s_other = CreateWindowExW(0, L"STATIC", L"mf-capture-steal", WS_POPUP,
                                            0, 0, 10, 10, nullptr, nullptr,
                                            GetModuleHandleW(nullptr), nullptr);
      if (s_other) SetCapture(s_other);
      {
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < 80) {
          MSG m{};
          while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
          Sleep(4);
        }
      }
      // 无论是否收起，先把测试用的捕获/窗口清干净（不污染后续用例）
      ReleaseCapture();
      if (s_other) { DestroyWindow(s_other); s_other = nullptr; }
      Check(L"面板外点击收起：捕获转移 → 收起（SetCapture 路径，不依赖激活）",
            exp3 && !widget.expanded(),
            std::wstring(L"展开=") + (exp3 ? L"1" : L"0") + L" 原持有捕获=" +
                (hadCapture ? L"1" : L"0") + L" expanded=" + (widget.expanded() ? L"1" : L"0"));

      // ③-b ★ 2026-10-15 回归守卫（用户上报「又出现点击其他地方无法收起」）：
      //   展开态持有捕获时，"点窗外"的一击会**直接送到我们这里**（WM_LBUTTONDOWN，
      //   坐标为窗外），而不是走 WM_CAPTURECHANGED。旧代码**没有 None 分支** ⇒ 一击被吞掉。
      //   本用例把"窗外一击"真的投进来，断言必须收起。
      //   ⚠ 破坏方式（门禁 0）：删掉 WM_LBUTTONDOWN 里的 `else { if (expanded_) SetExpanded(false); }`
      //     ⇒ 本条必须报红。
      {
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        widget.SetExpanded(true);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        const bool expB = widget.expanded();
        // 构造"窗外"坐标：窗口矩形右下角再外推 200px，再换成客户区坐标投递
        const RECT wr0 = widget.rect();
        POINT outside{wr0.right + 200, wr0.bottom + 200};
        POINT client = outside;
        ScreenToClient(h, &client);
        PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON,
                     MAKELPARAM((short)client.x, (short)client.y));
        {
          const DWORD t0 = GetTickCount();
          while (GetTickCount() - t0 < 60) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            Sleep(4);
          }
        }
        Check(L"面板外点击收起：捕获期内收到**窗外一击** → 收起（回归守卫）",
              expB && !widget.expanded(),
              std::wstring(L"窗外坐标=(") + std::to_wstring(outside.x) + L"," +
                  std::to_wstring(outside.y) + L") 客户端=(" + std::to_wstring(client.x) + L"," +
                  std::to_wstring(client.y) + L") expanded=" +
                  (widget.expanded() ? L"1" : L"0") + L"（应 0）");
      }

      // ③-c ★ 2026-10-18 · KI-187（用户两次纠正后的**最终口径**）
      //   「展开后的**内部任何地方**点击都不能收起，只有点击**外部**才会收起。」
      //     · 内部 = 整个面板矩形（**圆角不参与**，四个角也算内部）
      //     · 外部 = 面板矩形之外
      //   ⚠ 上一版把"圆角外侧"算成外部，被用户否掉；这一版按矩形重写。
      //   ⚠ 破坏方式（门禁 0）：把 RebuildPanelShape 改回"内缩圆角"
      //     ⇒ ③（角上一点）必须报红；或把 HitTestPart 的 icon 判定提到面板之前
      //     ⇒ ②（原点位一点）必须报红。
      {
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        widget.SetExpanded(true);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

        const RECT lpanel = widget.GlassRect();
        const RECT wr = widget.rect();
        const int lw = lpanel.right - lpanel.left;
        const int lh = lpanel.bottom - lpanel.top;
        const bool panelInside = (lpanel.left >= wr.left && lpanel.top >= wr.top &&
                                  lpanel.right <= wr.right && lpanel.bottom <= wr.bottom);

        // ⚠⚠ 2026-10-18 实测：**必须投递 DOWN + UP 两击**。
        //   首版只投了 WM_LBUTTONDOWN ⇒ 产品里"切换展开态"在 **WM_LBUTTONUP** 的
        //   `ToggleExpand()` 里 ⇒ 四条 KI-187 断言全是**空转**（点击根本没发生），
        //   连"把 icon 判定插到最前"的破坏都抓不到（门禁 0 实测：破坏后仍 240/0 全绿）。
        //   这就是 KI-082 同族：投递消息不等于走真实交互路径。
        auto clickAt = [&](POINT screenPt) {
          POINT cl = screenPt;
          ScreenToClient(h, &cl);
          const LPARAM lp = MAKELPARAM((short)cl.x, (short)cl.y);
          PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lp);
          const DWORD t0 = GetTickCount();
          while (GetTickCount() - t0 < 30) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            Sleep(4);
          }
          PostMessageW(h, WM_LBUTTONUP, 0, lp);   // ← 收起/展开真正发生在这里
          const DWORD t1 = GetTickCount();
          while (GetTickCount() - t1 < 60) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            Sleep(4);
          }
        };
        auto reExpand = [&]() {
          widget.SetExpanded(false);
          while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
          widget.SetExpanded(true);
          while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        };

        // ① 面板**中心**（内部）⇒ 不收起
        {
          reExpand();
          const POINT center{lpanel.left + lw / 2, lpanel.top + lh / 2};
          clickAt(center);
          Check(L"KI-187 ①：面板中心一击 **不**收起（内部）", widget.expanded(),
                L"中心=(" + std::to_wstring(center.x) + L"," + std::to_wstring(center.y) +
                    L") 展开=" + std::wstring(widget.expanded() ? L"1" : L"0") + L"（应 1）");
        }

        // ② 原来的**图标位置**（展开态它已被面板盖住）⇒ 不收起
        //   这是用户报的现象本体：旧实现把 icon 判定排在面板前 ⇒ 命中 IconTile ⇒ ToggleExpand ⇒ 收起。
        {
          reExpand();
          const POINT iconPos{widget.layout().icon.left + 4, widget.layout().icon.top + 4};
          const bool inPanel = PtInRect(&lpanel, iconPos) != FALSE;
          const bool before = widget.expanded();
          clickAt(iconPos);
          Check(L"KI-187 ②：展开态点**原图标位置**（已被面板覆盖）→ **不**收起",
                inPanel && before && widget.expanded(),
                L"原点=(" + std::to_wstring(iconPos.x) + L"," + std::to_wstring(iconPos.y) +
                    L") 在面板内=" + std::wstring(inPanel ? L"1" : L"0") +
                    L" 点击前展开=" + std::wstring(before ? L"1" : L"0") +
                    L" 点击后展开=" + std::wstring(widget.expanded() ? L"1" : L"0") + L"（应 1）");
        }

        // ③ 面板**四角内侧**（圆角外侧那块）⇒ 仍算内部，不收起（用户口径的直接体现）
        {
          reExpand();
          // ⚠ 用**当前**面板矩形重取（上面的 reExpand 会重排；别用块作用域外那份 lpanel）
          const RECT lp3 = widget.GlassRect();
          const RECT wr3 = widget.rect();
          // 四角内侧 2px：这些像素在圆角外侧，但按"内部=完整矩形"仍必须算内部
          const POINT corners[4] = {{lp3.left + 2, lp3.top + 2},
                                    {lp3.right - 3, lp3.top + 2},
                                    {lp3.left + 2, lp3.bottom - 3},
                                    {lp3.right - 3, lp3.bottom - 3}};
          int stayed = 0;
          for (int i = 0; i < 4; ++i) {
            if (widget.HitTestPart(corners[i]) == mf::FolderWindow::HitPart::Panel) ++stayed;
          }
          const bool before3 = widget.expanded();
          clickAt(corners[0]);
          Check(L"KI-187 ③：面板四角内侧（圆角外的像素）也算内部 → 不收起",
                stayed == 4 && before3 && widget.expanded(),
                L"四角命中 Panel 的个数=" + std::to_wstring(stayed) + L"（应 4） 面板=" +
                    RectStr(lp3) + L" 窗=" + RectStr(wr3) + L" 点击前=" +
                    std::wstring(before3 ? L"1" : L"0") + L" 点击后=" +
                    std::wstring(widget.expanded() ? L"1" : L"0") + L"（应 1）");
        }

        // ④ 面板**外部**（窗口矩形外的右下 200px）⇒ 必须收起
        {
          reExpand();
          const POINT outside{wr.right + 200, wr.bottom + 200};
          const bool before = widget.expanded();
          clickAt(outside);
          Check(L"KI-187 ④：面板**外部**一击 → 收起",
                before && !widget.expanded() && panelInside,
                L"外部点=(" + std::to_wstring(outside.x) + L"," + std::to_wstring(outside.y) +
                    L") 点击前展开=" + std::wstring(before ? L"1" : L"0") +
                    L" 点击后展开=" + std::wstring(widget.expanded() ? L"1" : L"0") + L"（应 0）");
        }

        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      }

      // ④ 负向：**收起态**失活不得触发任何动作
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      PostMessageW(h, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, 0), 0);
      {
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < 40) {
          MSG m{};
          while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
          Sleep(4);
        }
      }
      Check(L"面板外点击收起：收起态失活为无操作（幂等）", !widget.expanded(), L"expanded=0");

      // ⑤ 负向：**激活**（WA_ACTIVE / 获得焦点）绝不允许收起
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      PostMessageW(h, WM_ACTIVATE, MAKEWPARAM(WA_ACTIVE, 0), 0);
      PostMessageW(h, WM_SETFOCUS, 0, 0);
      {
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < 40) {
          MSG m{};
          while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
          Sleep(4);
        }
      }
      Check(L"面板外点击收起：激活/获得焦点不收起（负向）",
            widget.expanded(),
            std::wstring(L"expanded=") + (widget.expanded() ? L"1" : L"0"));
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }

    // 复位到中部（后续定序截图依赖坐标）（B4k：基准 = 锚点）
    {
      const POINT a = widget.anchorForTest();
      widget.DragBy(POINT{wa0.left + 200 - a.x, wa0.top + 200 - a.y});
    }
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  }

  // ================= ⑦ 定序截图（B4 切片 4：收起 / 动画中 / 展开完成） =================
  Row(L"\n## 定序截图");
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
        Check(L"渲染到缓冲（定序截图）", false, std::wstring(L"失败: ") + s.name);
        continue;
      }
      const std::wstring png = dir + L"\\expand-" + s.name + L".png";
      if (Renderer::SavePng(png, surf)) {
        ++written;
        Row(L"     已写 " + png + L" (" + std::to_wstring(surf.w) + L"x" +
            std::to_wstring(surf.h) + L")");
      } else {
        Check(L"写 PNG（定序截图）", false, png);
      }
    }
    Check(L"定序截图 3 张全部落盘", written == 3, L"written=" + std::to_wstring(written));

    // 三张图的"内容量"必须递增（动画中应介于收起与展开之间）——
    //   这正是"动画真的在动"的可判定证据，而不是三张一样的图。
    auto opaqueOf = [&dir](const std::wstring& path) -> long long {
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
    Row(L"     PNG 体积：收起=" + std::to_wstring(a) + L" 动画中=" + std::to_wstring(b) +
        L" 展开=" + std::to_wstring(c));
    Check(L"展开完成 PNG 明显大于收起态（内容真的变多）", a > 0 && c > a * 2,
          L"收起=" + std::to_wstring(a) + L" 展开=" + std::to_wstring(c));
    Check(L"动画中 PNG 介于收起与展开之间", a > 0 && b > a && b < c,
          L"收起=" + std::to_wstring(a) + L" 动画中=" + std::to_wstring(b) + L" 展开=" +
              std::to_wstring(c));
  }

  // ================= ⑦b 窗口生长 + Launchpad 式内容交叉淡变（2026-10-15） =================
  // 为什么单开一节：这是**新机制**（逐帧改真实窗口矩形 + 两趟复合渲染），
  //   与 ⑦ 的"内容缩放"是两条路。若不单独断言，把 AnimatedWidgetRect 换回终态矩形、
  //   或把交叉淡变的权重曲线写成常量时，既有断言**全绿** ——
  //   属 KI-088/KI-102/KI-105 同族（新增机制零覆盖 / 弱断言）。
  Row(L"\n## 窗口生长 + Launchpad 式内容交叉淡变");
  {
    // ---- (a) GrowRect 纯函数：四角的固定角必须**逐帧不动** ----
    // from/to 故意互不相同，任何一条边插值错位都会被抓到。
    const RECT gFrom{100, 200, 220, 345};
    const RECT gTo{300, 420, 705, 970};
    // ---- (a) GrowRect 纯函数：**中心铺开**（口径修正后）----
    // 用户试用后明确否决了"固定一个角向对角打开"，改为"缓缓铺开"。
    // 因此判据也随之改变 —— 不再是"某个角不动"，而是：
    //   · 两端精确；
    //   · 尺寸单调增大；
    //   · **中心沿直线从起点中心平移到终点中心**（p=0.5 时恰为中点）；
    //   · **四角都不固定**（任一角在 p=0.25 与 p=0.75 都不与起点角重合）——
    //     这正是"不是向一边打开"的可判定形式。
    {
      const RECT r25 = mf::FolderWindow::GrowRectForTest(0.25, gFrom, gTo);
      const RECT r50 = mf::FolderWindow::GrowRectForTest(0.50, gFrom, gTo);
      const RECT r75 = mf::FolderWindow::GrowRectForTest(0.75, gFrom, gTo);
      const RECT g0 = mf::FolderWindow::GrowRectForTest(0.0, gFrom, gTo);
      const RECT g1 = mf::FolderWindow::GrowRectForTest(1.0, gFrom, gTo);
      const long long w25 = r25.right - r25.left, w50 = r50.right - r50.left;
      const long long w75 = r75.right - r75.left;
      const long long h25 = r25.bottom - r25.top, h75 = r75.bottom - r75.top;
      Check(L"生长尺寸：宽高 0→1 单调增大",
            w25 < w50 && w50 < w75 && w75 < (g1.right - g1.left) && h25 < h75,
            L"w(.25/.5/.75)=" + std::to_wstring(w25) + L"/" + std::to_wstring(w50) + L"/" +
                std::to_wstring(w75) + L" h(.25/.75)=" + std::to_wstring(h25) + L"/" +
                std::to_wstring(h75));
      Check(L"生长端点：p=0 逐值等于起点矩形",
            g0.left == gFrom.left && g0.top == gFrom.top && g0.right == gFrom.right &&
                g0.bottom == gFrom.bottom, L"p=0 应逐值等于收起态包围盒");
      Check(L"生长端点：p=1 逐值等于终点矩形",
            g1.left == gTo.left && g1.top == gTo.top && g1.right == gTo.right &&
                g1.bottom == gTo.bottom, L"p=1 应逐值等于展开包围盒");
      // 中心铺开的核心判据：p=0.5 的中心 == 两端中心的中点（容许 1px 取整）
      {
        const double wantCx = ((gFrom.left + gFrom.right) / 2.0 + (gTo.left + gTo.right) / 2.0) / 2.0;
        const double wantCy = ((gFrom.top + gFrom.bottom) / 2.0 + (gTo.top + gTo.bottom) / 2.0) / 2.0;
        const double gotCx = (r50.left + r50.right) / 2.0;
        const double gotCy = (r50.top + r50.bottom) / 2.0;
        Check(L"中心铺开：p=0.5 的中心 = 两端中心的中点（±1px）",
              std::abs(gotCx - wantCx) <= 1.0 && std::abs(gotCy - wantCy) <= 1.0,
              L"实测=(" + std::to_wstring((int)gotCx) + L"," + std::to_wstring((int)gotCy) +
                  L") 期望=(" + std::to_wstring((int)wantCx) + L"," + std::to_wstring((int)wantCy) + L")");
      }
      // "不是向一边打开"的可判定形式：四角在中途都不等于起点的对应角
      {
        bool anyFixed = false;
        const LONG sxs[2] = {gFrom.left, gFrom.right};
        const LONG sys[2] = {gFrom.top, gFrom.bottom};
        for (int i = 0; i < 2; ++i) {
          for (int j = 0; j < 2; ++j) {
            if ((r25.left == sxs[i] || r25.right == sxs[i]) &&
                (r25.top == sys[j] || r25.bottom == sys[j])) {
              // 该角与起点某角重合 —— 但需排除"恰好同边插值到同值"的巧合：
              //   只有当**两条边都未动**时才算"固定角"。
              const bool lxFixed = (r25.left == gFrom.left);
              const bool rxFixed = (r25.right == gFrom.right);
              const bool tyFixed = (r25.top == gFrom.top);
              const bool byFixed = (r25.bottom == gFrom.bottom);
              if ((lxFixed || rxFixed) && (tyFixed || byFixed)) anyFixed = true;
            }
          }
        }
        Check(L"中心铺开：p=0.25 不存在被钉死的角（不是向一边打开）", !anyFixed,
              std::wstring(L"存在固定角=") + (anyFixed ? L"是（回归！）" : L"否") +
                  L" 实测=[" + std::to_wstring(r25.left) + L"," + std::to_wstring(r25.top) + L"," +
                  std::to_wstring(r25.right) + L"," + std::to_wstring(r25.bottom) + L"] 起点=[" +
                  std::to_wstring(gFrom.left) + L"," + std::to_wstring(gFrom.top) + L"," +
                  std::to_wstring(gFrom.right) + L"," + std::to_wstring(gFrom.bottom) + L"]");
      }
    }

    // ---- (b) 产品路径：生长起点就是收起态包围盒（接线已接上）----
    {
      const RECT blk = widget.layout().collapsedWidgetRect;
      const RECT at0 = widget.AnimatedRectForTest(0.0);
      const RECT at1 = widget.AnimatedRectForTest(1.0);
      Check(L"生长起点 == 收起态包围盒（接线已接上）",
            at0.left == blk.left && at0.top == blk.top && at0.right == blk.right &&
                at0.bottom == blk.bottom,
            L"p=0=(" + std::to_wstring(at0.left) + L"," + std::to_wstring(at0.top) + L"," +
                std::to_wstring(at0.right) + L"," + std::to_wstring(at0.bottom) + L") 收起态=(" +
                std::to_wstring(blk.left) + L"," + std::to_wstring(blk.top) + L"," +
                std::to_wstring(blk.right) + L"," + std::to_wstring(blk.bottom) + L")");
      const RECT wid = widget.layout().widget;
      Check(L"生长终点 == 展开包围盒（接线已接上）",
            at1.left == wid.left && at1.top == wid.top && at1.right == wid.right &&
                at1.bottom == wid.bottom,
            L"p=1=(" + std::to_wstring(at1.left) + L"," + std::to_wstring(at1.top) + L"," +
                std::to_wstring(at1.right) + L"," + std::to_wstring(at1.bottom) + L") 展开=(" +
                std::to_wstring(wid.left) + L"," + std::to_wstring(wid.top) + L"," +
                std::to_wstring(wid.right) + L"," + std::to_wstring(wid.bottom) + L")");
    }

    // ---- (c) D59：**亚像素内容几何**（窗口必须整数，内容必须是小数）----
    //   为什么单独一组（known-issues §57.3「末段整数台阶」）：动画后段每帧位移 <1px，
    //   窗口 `lround` 后会出现"隔 1~3 帧跳 1px"。D59 的做法是**把窗口取整与内容几何解耦**，
    //   本组三条就是它的可反证形式 —— 任何"退回整数几何"的改动都会当场报红：
    //     ① 端点仍逐值等于两端（不许因为改算法而动端点，D38/D43 依赖它）；
    //     ② 中途的宽/高**不是整数**（若 GrowRectF 被改成取整 ⇒ worstFrac 恒 0 ⇒ 红）；
    //     ③ 存在大量"窗口矩形没变、内容却动了 0.1px 以上"的相邻帧 —— 这正是台阶被消掉的直接证据。
    {
      const RECT from = widget.layout().collapsedWidgetRect;
      const RECT to = widget.layout().widget;
      // ⚠ 命名带 ff 前缀：外层的 f0/f1 是"帧样本"，同名会被 /W4 判 C4456 遮蔽
      const mf::FloatRect ff0 = widget.AnimatedFloatRectForTest(0.0);
      const mf::FloatRect ff1 = widget.AnimatedFloatRectForTest(1.0);
      Check(L"D59 亚像素端点：p=0 的浮点矩形逐值 == 收起端",
            ff0.left == (float)from.left && ff0.top == (float)from.top &&
                ff0.right == (float)from.right && ff0.bottom == (float)from.bottom,
            L"浮点=(" + std::to_wstring(ff0.left) + L"," + std::to_wstring(ff0.top) + L"," +
                std::to_wstring(ff0.right) + L"," + std::to_wstring(ff0.bottom) +
                L") 期望逐值等于收起端");
      Check(L"D59 亚像素端点：p=1 的浮点矩形逐值 == 展开端",
            ff1.left == (float)to.left && ff1.top == (float)to.top &&
                ff1.right == (float)to.right && ff1.bottom == (float)to.bottom,
            L"浮点=(" + std::to_wstring(ff1.left) + L"," + std::to_wstring(ff1.top) + L"," +
                std::to_wstring(ff1.right) + L"," + std::to_wstring(ff1.bottom) +
                L") 期望逐值等于展开端");

      double worstFrac = 0.0;       // 宽/高偏离整数的最远值
      double maxGap = 0.0;          // 窗口比内容最多大多少（每边）
      bool contained = true;        // 内容是否恒被整数窗口包含
      int subPixelMoves = 0;        // "窗口没变、内容动了 >0.1px" 的相邻帧数
      int subPixelFrames = 0;       // 内容不是整数像素的帧数
      RECT prevR{};
      mf::FloatRect prevF{};
      bool havePrev = false;
      for (int i = 1; i <= 400; ++i) {          // p = 0.5%~99.5%，步长 0.25%
        const double p = (double)i * 0.0025;
        const RECT r = widget.AnimatedRectForTest(p);
        const mf::FloatRect f = widget.AnimatedFloatRectForTest(p);
        const double fw = (double)f.right - (double)f.left;
        const double fh = (double)f.bottom - (double)f.top;
        const double frac = (std::max)(std::fabs(fw - std::round(fw)), std::fabs(fh - std::round(fh)));
        if (frac > worstFrac) worstFrac = frac;
        if (frac > 0.05) ++subPixelFrames;
        if (f.left < (float)r.left - 0.001f || f.top < (float)r.top - 0.001f ||
            f.right > (float)r.right + 0.001f || f.bottom > (float)r.bottom + 0.001f) {
          contained = false;
        }
        const double gapL = (double)f.left - (double)r.left;
        const double gapT = (double)f.top - (double)r.top;
        const double gapR = (double)r.right - (double)f.right;
        const double gapB = (double)r.bottom - (double)f.bottom;
        const double g = (std::max)((std::max)(gapL, gapT), (std::max)(gapR, gapB));
        if (g > maxGap) maxGap = g;
        if (havePrev) {
          const bool sameWindow = (r.left == prevR.left && r.top == prevR.top &&
                                   r.right == prevR.right && r.bottom == prevR.bottom);
          const double d = (std::max)(std::fabs((double)f.right - (double)prevF.right),
                                      std::fabs((double)f.bottom - (double)prevF.bottom));
          if (sameWindow && d > 0.1) ++subPixelMoves;
        }
        prevR = r;
        prevF = f;
        havePrev = true;
      }
      Check(L"D59 中途内容几何是**小数**（400 帧里 >200 帧宽/高非整数；退回整数取整 ⇒ 恒 0 ⇒ 红）",
            subPixelFrames > 200,
            L"非整数帧=" + std::to_wstring(subPixelFrames) + L"/400，最大偏离整数=" +
                std::to_wstring(worstFrac) + L"px");
      Check(L"D59 内容恒被整数窗口完整包含（向外取整），每边余量 <1px",
            contained && maxGap < 1.001,
            std::wstring(contained ? L"包含=是" : L"包含=**否**（内容会被窗口裁掉）") +
                L"，最大余量=" + std::to_wstring(maxGap) + L"px");
      Check(L"D59 存在「窗口没变、内容动了 >0.1px」的相邻帧（台阶被消掉的直接证据；取整口径 ⇒ 0 ⇒ 红）",
            subPixelMoves >= 20,
            L"实测=" + std::to_wstring(subPixelMoves) +
                L" 对（399 对相邻帧中；窗口按 1px 台阶走，内容按小数走）");
    }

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
        Check(L"D65 首帧无跳变：" + c.name + L"（p→0⁺ 与收起端差 ≤0.01px）",
              dwE <= 0.01 && dhE <= 0.01,
              L"Δw=" + std::to_wstring(dwE) + L"px Δh=" + std::to_wstring(dhE) +
                  L"px（等比口径在空态此处 Δh≈40.5px）");

        // ② 逐轴线性：宽、高各自走各自的中点（等比口径只有"短边"那一轴对，另一轴会偏）
        const mf::FloatRect m = mf::FolderWindow::GrowRectFForTest(0.5, c.from, c.to);
        const double mw = (double)m.right - (double)m.left;
        const double mh = (double)m.bottom - (double)m.top;
        const double expW = (w0 + w1) / 2.0;
        const double expH = (h0 + h1) / 2.0;
        Check(L"D65 逐轴线性：p=0.5 时宽高**各自**为两端中点（非等比）",
              std::fabs(mw - expW) <= 0.01 && std::fabs(mh - expH) <= 0.01,
              L"实测 " + std::to_wstring(mw) + L"×" + std::to_wstring(mh) + L"，期望 " +
                  std::to_wstring(expW) + L"×" + std::to_wstring(expH) + L"（等比会给 " +
                  std::to_wstring(w1 * (std::min(w0 / w1, h0 / h1) + 1.0) / 2.0) + L"×" +
                  std::to_wstring(h1 * (std::min(w0 / w1, h0 / h1) + 1.0) / 2.0) + L"）");

        // ③ 全段端点闭合：p=1 必须逐值等于 to（浮点 epsilon 级）
        const mf::FloatRect f1 = mf::FolderWindow::GrowRectFForTest(1.0, c.from, c.to);
        Check(L"D65 终点闭合：" + c.name + L"（p=1 逐值等于展开端）",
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
        Check(L"D65 判停行程与几何同源（TravelPx == max(|Δw|,|Δh|)）",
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
      Check(L"D59 接线：生长期间渲染器**每帧**都收到浮点视口（漏接 viewportF ⇒ 0 帧 ⇒ 红）",
            validFrames >= 10,
            L"收到=" + std::to_wstring(validFrames) + L" 帧（展开段约 60 帧）");
      Check(L"D59 接线：其中**多数帧**的视口宽/高是小数（亚像素真的进了渲染器，不是只传整数）",
            validFrames > 0 && fracFrames * 2 >= validFrames,
            L"小数帧=" + std::to_wstring(fracFrames) + L"/" + std::to_wstring(validFrames));
      Check(L"D59 接线：静止帧**不带**浮点视口（静止/翻页仍走整数视口，行为不变）", !after.valid(),
            std::wstring(after.valid() ? L"静止帧仍带视口 ⇒ 分派条件写宽了" : L"静止帧视口=空"));
    }

    // ---- (c) 交叉淡变权重曲线：端点必须精确、重叠区不得为空 ----
    {
      Check(L"交叉淡变：p=0 块权重=1.0（起点就是块本身）",
            mf::Renderer::BlockAlphaFor(0.0) == 1.0f,
            L"实测=" + std::to_wstring(mf::Renderer::BlockAlphaFor(0.0)));
      Check(L"交叉淡变：p=0 面板权重=0.0（面板内容尚未出现）",
            mf::Renderer::PanelAlphaFor(0.0) == 0.0f,
            L"实测=" + std::to_wstring(mf::Renderer::PanelAlphaFor(0.0)));
      Check(L"交叉淡变：p=1 块权重=0.0、面板权重=1.0（终点就是面板本身）",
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
      Check(L"交叉淡变：全程权重和 > 0（不存在空帧）", minSum > 0.0,
            L"最小权重和=" + std::to_wstring(minSum));
      // 单调性：块权重不增、面板权重不减（不会"回弹"造成闪动）
      bool mono = true;
      for (int i = 1; i <= 100; ++i) {
        const double p0 = (i - 1) / 100.0, p1 = i / 100.0;
        if (mf::Renderer::BlockAlphaFor(p1) > mf::Renderer::BlockAlphaFor(p0) + 1e-6) mono = false;
        if (mf::Renderer::PanelAlphaFor(p1) < mf::Renderer::PanelAlphaFor(p0) - 1e-6) mono = false;
      }
      Check(L"交叉淡变：块权重单调不增、面板权重单调不减", mono, mono ? L"单调" : L"有回弹");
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
      Check(L"D41 名称 alpha：下界精确为 0（t=0.55 才开始出现）",
            mf::Renderer::NameAlphaFor(0.55) == 0.0f,
            L"实测=" + std::to_wstring(mf::Renderer::NameAlphaFor(0.55)));
      Check(L"D41 名称 alpha：上界精确为 1（t=0.80 已完全可见）",
            mf::Renderer::NameAlphaFor(0.80) == 1.0f,
            L"实测=" + std::to_wstring(mf::Renderer::NameAlphaFor(0.80)));
      const float mid = mf::Renderer::NameAlphaFor(0.675);
      Check(L"D41 名称 alpha 与几何**同相**（中点 t=0.675 ⇒ 0.5，换回旧窗口即红）",
            std::fabs(mid - 0.5f) < 1e-5f,
            L"实测=" + std::to_wstring(mid) + L" 期望=0.5");
      bool mono2 = true;
      for (int i = 1; i <= 200; ++i) {
        const double p0 = (i - 1) / 200.0, p1 = i / 200.0;
        if (mf::Renderer::NameAlphaFor(p1) < mf::Renderer::NameAlphaFor(p0) - 1e-6) mono2 = false;
      }
      Check(L"D41 名称 alpha 单调不减（不会先亮后暗）", mono2, mono2 ? L"单调" : L"有回落");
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
      Check(L"生长定序帧：窗口尺寸 == 展开包围盒尺寸",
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
        Check(L"渲染生长帧", false, L"progress=" + std::to_wstring(p));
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
    Check(L"生长定序帧 5 张全部落盘", grown == 5, L"written=" + std::to_wstring(grown));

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
      Check(L"D37 细粒度生长帧 21 张全部落盘", fine == 21, L"written=" + std::to_wstring(fine));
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
      Check(L"D40 真实收起动画逐帧 dump（≥10 帧，供间距量测）", col >= 10,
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
        Check(L"D53b 收起端过冲帧的画面必须仍是「收起态」（临界阻尼下应为 0 帧）",
              okEnd && framesOk && pixelsOk,
              L"过冲帧=" + std::to_wstring(overFrames) + L"（ζ=" + std::to_wstring(zNow) +
                  L"：临界支期望 0 帧）与静止收起态的 8×8 亮度指纹最大差=" +
                  std::to_wstring((int)(maxDist + 0.5)) + L"（阈值 ≤12）@progress=" +
                  std::to_wstring(maxDistAt) +
                  L"；撤掉 D53b 修复后实测差 = 35（同一夹具、11 个过冲帧全员劣化）");
      }
    }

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
      Check(L"D46 真实展开动画逐帧 dump（≥10 帧，供包含性量测）", col >= 10,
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
        Check(L"D53 画面冻结守卫：最长「连续相同画面」时长 ≤ 15% 契约时长",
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
          Row(L"     发帧间隔分布（诊断，未判红）：min=" + std::to_wstring(sorted.front()) +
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
    Check(L"画布面积逐帧严格递增（窗口真的在长大，而非瞬跳终态）", growing, list);
    Row(L"     面积：" + list);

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
    Check(L"形变起点(p=0)与收起态的不透明像素数一致（起点就是块本身，不是空白帧）",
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
    Check(L"形变终点(p=1)与展开态的不透明像素数一致（终点就是面板本身）",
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
      Check(L"D53 过冲**上屏**：p=1.0152 的位图大于终态（窗口真的外推了）",
            okEnd && okOver && overS.w > endS.w && overS.h > endS.h,
            L"p=1.0=" + std::to_wstring(endS.w) + L"x" + std::to_wstring(endS.h) + L" p=1.0152=" +
                std::to_wstring(overS.w) + L"x" + std::to_wstring(overS.h) +
                L"（旧实现两者相等 —— `p>=1 return to` + 渲染侧夹取）");
      Check(L"D53 过冲**上屏**：过冲帧与终态帧的重叠区像素不同（内容也一起外推）",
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
      Row(L"     形变全程采样：" + trace);
      Check(L"形变全程容器在场（不存在「无容器空白帧」）", noContainer == 0,
            L"缺容器帧数=" + std::to_wstring(noContainer) + L"/" + std::to_wstring(frames) +
                L" 最少 draws=" + std::to_wstring(minDraws));
      // ---- KI-177（D56）：`形变全程容器唯一（两趟若都画容器，几何必须重合）` **已删除** ----
      //   原因同上：两趟复合路径删除后该断言结构性恒绿（永远绿的夹具与永远失败的夹具同样危险）。
      Check(L"形变全程内容量只增不减（不出现「先塌陷再弹回」）", dips == 0,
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
      Row(L"     内容 vs 容器（每 2% 一帧，报「越出 > 0」与每 10%）：" + trace);
      // ⚠ 判据（用户：「尽量让内部始终在外框里面」）：**内容不得越出容器**。
      //   容差 0：这是几何包含关系，不是"差不多"。实测（修复前）最大越出 **29px**（p≈50%），
      //     12/50 帧越出 —— 目视就是"图标戳出玻璃框外"。
      Check(L"D46 形变全程内容不越出容器（越出量 ≤ 0px，逐帧硬判据）",
            samples > 0 && violating == 0,
            L"越出帧数=" + std::to_wstring(violating) + L"/" + std::to_wstring(samples) +
                L" 最大越出=" + std::to_wstring(worstMargin) + L"px @ p=" +
                std::to_wstring((int)(worstP * 100 + 0.5)) + L"%（左" +
                std::to_wstring(worstL) + L" 上" + std::to_wstring(worstT) + L" 右" +
                std::to_wstring(worstR) + L" 下" + std::to_wstring(worstB) + L"）窗口=" +
                std::to_wstring(worstW) + L"x" + std::to_wstring(worstH));
      Check(L"D46 包含性采样覆盖有效（无「找不到内容」的空帧）", empty == 0,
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
        Check(L"D50 形变全程容器落在窗口内（越出 ≤1px，含 1px 描边的半个像素）", worstOut <= 1,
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
        Check(L"D65 容器圆角全程连续（相邻 1% 帧半径变化 ≤1px；漏插值/单位切换 ⇒ 红）",
              frames >= 50 && maxDR <= 1.0,
              L"最大跳变=" + std::to_wstring(maxDR) + L"px @ p=" +
                  std::to_wstring((int)(maxRP * 100 + 0.5)) + L"%，采样=" +
                  std::to_wstring(frames) + L" 帧");
        Check(L"D65 容器尺寸全程连续（相邻 1% 帧宽高变化 ≤8px；整数台阶/分支切换 ⇒ 红）",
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
        Row(L"     右侧角落：work=(0,0)-(" + std::to_wstring(wa.right) + L"," +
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
        Row(L"     右侧角落展开：采样=" + std::to_wstring(nF) + L" 容器越窗 左=" +
            std::to_wstring(worstOutL) + L" 上=" + std::to_wstring(worstOutT) + L" 右=" +
            std::to_wstring(worstOutR) + L" 下=" + std::to_wstring(worstOutB) +
            L"px（>0 表示被窗口裁掉）");
        Row(L"     右侧角落展开：**内容**(图标∪白字) 越窗 左=" + std::to_wstring(worstConL) +
            L" 上=" + std::to_wstring(worstConT) + L" 右=" + std::to_wstring(worstConR) +
            L" 下=" + std::to_wstring(worstConB) + L"px（>0 表示内容被裁；首帧越左 p=" +
            std::to_wstring((int)(atConP * 100 + 0.5)) + L"%）");
        // ⚠ 判据：在**贴右边**的位置，容器与内容都不得越出窗口（左边界尤甚 —— 用户报的"像被裁了"）。
        Check(L"D51 右侧角落：形变全程容器不越出窗口（左边界尤甚）",
              nF > 0 && worstOutL <= 1 && worstOutT <= 1 && worstOutR <= 1 && worstOutB <= 1,
              L"采样=" + std::to_wstring(nF) + L" 越窗 左=" + std::to_wstring(worstOutL) +
                  L" 上=" + std::to_wstring(worstOutT) + L" 右=" + std::to_wstring(worstOutR) +
                  L" 下=" + std::to_wstring(worstOutB) + L"px（首帧越左 p=" +
                  std::to_wstring((int)(atP * 100 + 0.5)) + L"%）窗口=" + RectStr(wrR));
        Check(L"D51 右侧角落：形变全程**内容**不越出窗口（贴边时文字易被裁）",
              nF > 0 && worstConL <= 1 && worstConT <= 1 && worstConR <= 1 && worstConB <= 1,
              L"内容越窗 左=" + std::to_wstring(worstConL) + L" 上=" + std::to_wstring(worstConT) +
                  L" 右=" + std::to_wstring(worstConR) + L" 下=" + std::to_wstring(worstConB) +
                  L"px（首帧越左 p=" + std::to_wstring((int)(atConP * 100 + 0.5)) + L"%）");
      }
      Check(L"D46 每帧都能读到容器几何审计（不是「没画容器」）", noAudit == 0,
            L"无审计帧=" + std::to_wstring(noAudit) + L"/" + std::to_wstring(samples));
    }

    // ---- D47（2026-10-16 用户：「展开后可以不用显示每格的小框」）----
    //   断言：展开态**每个图标框的四边中点不得出现"1px 亮描边"**（就是用户说的那圈小框）。
    //   判据 = **局部极值**（这条判据能反证，而且抗图标内容干扰）：
    //     描边像素必须**同时亮于其外侧 3px 与内侧 3px**的邻居。
    //     实测（同一帧、删描边前后逐点对照，见本轮证据）：
    //       · 有描边：边界像素亮于内外两侧 ⇒ **本夹具 36/36 条边**都构成极值，
    //                 最大外差 **19**（逐点在描边正上时可达 40~64，本夹具按几何框边中点采样，
    //                 与描边路径可能差 1~2px，故读到的差偏小）
    //       · 无描边：36 条边的最大外差 **0**（边界即玻璃或图标内容，差为 0）
    //   ⇒ 阈值取 **8**：无描边侧余量 8/1、有描边侧余量 19/8 ≈ 2.4x，两侧都稳。
    //   ⚠ 刻意**不**用"边界必须等于玻璃色"这种判据：那会因"图标内容刚好压到框边"而误报
    //     （本机这批记事本图标恰好两侧透明，换个图标集就会假红）。
    {
      widget.SetGrowAnimForTest(false);
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      RenderSurface f;
      if (!widget.RenderToSurface(1.0, &f)) {
        Check(L"D47 展开态每格无描边小框（四边中点无 1px 亮描边）", false, L"渲染失败");
      } else {
        const float sc = (float)dpi / 96.0f;
        const auto LB = widget.layout();
        const RECT wr = widget.rect();
        const float iconPx = (float)mf::Renderer::kIconDip * sc;
        auto lum = [&](int x, int y) -> int {
          if (x < 0 || y < 0 || x >= f.w || y >= f.h) return -1;
          const size_t k = ((size_t)y * (size_t)f.w + (size_t)x) * 4;
          const int B = f.bgra[k + 0], G = f.bgra[k + 1], R = f.bgra[k + 2];
          return (299 * R + 587 * G + 114 * B) / 1000;
        };
        int boxes = 0, spikes = 0, checked = 0;
        int worstDelta = -1000, wx = 0, wy = 0;
        const int kDelta = 8;    // 亮度差阈值（实测：无描边 0、有描边 19~64）
        for (int i = 0; i < 9 && i < LB.cellCount; ++i) {
          const RECT c0 = LB.cells[i];
          const float cw = (float)(c0.right - c0.left);
          const float ch = (float)(c0.bottom - c0.top);
          const float offX = (LB.cellOffsetPx > 0) ? (float)LB.cellOffsetPx : ((cw - iconPx) / 2.0f);
          const float offY = mf::Renderer::ExpandedIconOffsetY(ch, sc);
          const int bx0 = (int)std::lround((float)(c0.left - wr.left) + offX);
          const int by0 = (int)std::lround((float)(c0.top - wr.top) + offY);
          const int bx1 = bx0 + (int)std::lround(iconPx) - 1;
          const int by1 = by0 + (int)std::lround(iconPx) - 1;
          if (bx0 < 0 || by0 < 0 || bx1 >= f.w || by1 >= f.h) continue;
          ++boxes;
          const int midX = (bx0 + bx1) / 2, midY = (by0 + by1) / 2;
          // 四边中点 + 各自的内/外邻居方向
          const int px4[4] = {bx0, bx1, midX, midX};
          const int py4[4] = {midY, midY, by0, by1};
          const int dx4[4] = {1, -1, 0, 0};
          const int dy4[4] = {0, 0, 1, -1};
          for (int e = 0; e < 4; ++e) {
            const int inside = lum(px4[e] + dx4[e] * 3, py4[e] + dy4[e] * 3);
            const int edge = lum(px4[e], py4[e]);
            const int outside = lum(px4[e] - dx4[e] * 3, py4[e] - dy4[e] * 3);
            if (edge < 0 || inside < 0 || outside < 0) continue;
            ++checked;
            const int dIn = edge - inside;
            const int dOut = edge - outside;
            if (dIn > kDelta && dOut > kDelta) ++spikes;
            if (dOut > worstDelta) { worstDelta = dOut; wx = px4[e]; wy = py4[e]; }
          }
        }
        widget.SetGrowAnimForTest(false);
        Row(L"     展开态图标框描边检测：格数=" + std::to_wstring(boxes) + L" 采样边=" +
            std::to_wstring(checked) + L" 局部极值边=" + std::to_wstring(spikes) +
            L" 最大外差=" + std::to_wstring(worstDelta) + L" @(" + std::to_wstring(wx) + L"," +
            std::to_wstring(wy) + L")");
        Check(L"D47 展开态每格无描边小框（四边中点无 1px 亮描边）",
              boxes == 9 && spikes == 0,
              L"检测格数=" + std::to_wstring(boxes) + L" 局部极值边=" + std::to_wstring(spikes) +
                  L"/" + std::to_wstring(checked) + L" 最大外差=" + std::to_wstring(worstDelta) +
                  L"（阈值 " + std::to_wstring(kDelta) + L"；有描边时实测 40~64）");
      }
    }

    // ---- D48（2026-10-16 用户：「展开到完全展开停止的一瞬间，内部的文字会出现一瞬间小范围的移动」）----
    //   断言：**形变路径末帧的文字位置**与**静止展开态**必须重合。
    //
    //   ⚠⚠ 为什么必须在**屏幕坐标**里比（这是我量错过的坑，如实留痕）：
    //     形变末帧的窗口比终态**小 1~2px**（实测 p=0.997 时窗口 273~274，终态 275），
    //     而 `RenderToSurface` 的坐标原点**就是窗口左上角** ⇒ 两张图的"画布原点"差 1px。
    //     若直接比两张图里的像素坐标，会读出一个**恒定的 1px 假差异**
    //     （我第一版就是这么量的，差点把已经修好的东西当成"还差 1px"去继续改）。
    //     ⇒ 每次测量都把**该帧的窗口原点**加回去，换算成**屏幕坐标**再比。
    //
    //   判据：9 个格里"名称带"近白像素的**质心**在屏幕坐标下的偏移 ≤ 0.6px。
    //     为什么用质心而不是 bbox：bbox 分辨率只有 1px，而修好后真实残差在 0.0x px 量级
    //     （实测末帧 nameX=14.994 vs 静止 15.000 ⇒ 差 0.006px），bbox 分辨不出来。
    {
      const float sc = (float)dpi / 96.0f;
      const auto LB = widget.layout();
      // ⚠ D56（KI-176）：原先这里还有一个 `const float iconPx = ...` 与 `const float cw = ...`，
      //   两者都已不再被引用（C4189）⇒ 删除。判据只用下面的"同帧内文字 − 图标"相对量。
      // 在**同一帧内**同时求「名称带质心」与「图标质心」，返回 (文字 − 图标) 的偏移。
      //   ⚠ 为什么要相减：形变末帧的窗口比终态小 1~2px，而画布原点就是窗口左上角，
      //     直接比两张图的像素坐标会带一个 1px 的**原点差**（我量错过的坑）。
      //     文字与图标在同一帧里，相减后**原点与整体缩放都抵消**，剩下的才是真正关心的
      //     "文字相对图标有没有跳"。
      auto relOffset = [&](const RenderSurface& f, const RECT& cell, double* cx, double* cy,
                           long long* n) {
        const float ch = (float)(cell.bottom - cell.top);
        const float offY = mf::Renderer::ExpandedIconOffsetY(ch, sc);
        (void)offY;
        double tx = 0, ty = 0, ix = 0, iy = 0;
        long long tn = 0, in_ = 0;
        for (int y = 0; y < f.h; ++y) {
          for (int x = 0; x < f.w; ++x) {
            const size_t k = ((size_t)y * (size_t)f.w + (size_t)x) * 4;
            const int B = f.bgra[k + 0], G = f.bgra[k + 1], R = f.bgra[k + 2], A = f.bgra[k + 3];
            if (A <= 60) continue;
            const int mx = (R > G) ? (R > B ? R : B) : (G > B ? G : B);
            const int mn = (R < G) ? (R < B ? R : B) : (G < B ? G : B);
            if ((mx - mn) > 60) { ix += x; iy += y; ++in_; }              // 图标
            else if (A > 128 && R >= 235 && G >= 235 && B >= 235) { tx += x; ty += y; ++tn; }
          }
        }
        if (tn == 0 || in_ == 0) { *n = 0; return false; }
        *cx = tx / (double)tn - ix / (double)in_;
        *cy = ty / (double)tn - iy / (double)in_;
        *n = tn;
        return true;
      };
      widget.SetGrowAnimForTest(false);
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      RenderSurface fs;
      const bool okS = widget.RenderToSurface(1.0, &fs);   // 静止态（p≥0.999 走静止路径）
      // 2026-10-31：**必须在下一帧渲染前读**——ResetFrameAudit 每帧清空两个槽。
      float six = 0, siy = 0, sisz = 0, snx = 0, sny = 0, snw = 0, snh = 0;
      const bool boxS = widget.rendererForTest().lastItemBoxForTest(
          1, &six, &siy, &sisz, &snx, &sny, &snw, &snh);
      RenderSurface fm;
      widget.SetGrowAnimForTest(true);
      const bool okM = widget.RenderToSurface(0.99, &fm);  // 形变路径末段
      widget.SetGrowAnimForTest(false);
      float mix = 0, miy = 0, misz = 0, mnx = 0, mny = 0, mnw = 0, mnh = 0;
      const bool boxM = widget.rendererForTest().lastItemBoxForTest(
          0, &mix, &miy, &misz, &mnx, &mny, &mnw, &mnh);
      // ---- 2026-10-31：判据从"像素质心"换成**几何等式** ----
      //   "名称框中心 − 图标框中心"就是用户看到的那条偏移（0 = 名称正对图标）。
      //   旧判据用全帧近白像素质心，玻璃镜面环的高光也是近白像素且随容器轮廓移动
      //   ⇒ 同一份几何能读出 2.5px 的假差（实测两次改动的 dx 都落在 2.50~2.51）。
      //   几何量不经过像素采样，因此既能抓住真偏移，也不会因为高光/抗锯齿误报。
      const float sOff = (snx + snw * 0.5f) - (six + sisz * 0.5f);
      const float mOff = (mnx + mnw * 0.5f) - (mix + misz * 0.5f);
      const float geoDelta = std::fabs(sOff - mOff);                       // 两帧口径是否一致
      const float geoAbs = (std::max)(std::fabs(sOff), std::fabs(mOff));   // 名称是否正对图标
      double worst = 0.0, wx = 0.0, wy = 0.0;
      int pairs = 0, empty = 0;
      double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
      long long an = 0, bn = 0;
      // 像素质心统计**保留**，只作诊断打印（不再作判据，理由见上）。
      if (okS && okM) {
        if (relOffset(fs, LB.cells[0], &ax, &ay, &an) &&
            relOffset(fm, LB.cells[0], &bx, &by, &bn)) {
          ++pairs;
          wx = std::fabs(ax - bx); wy = std::fabs(ay - by);
          worst = (wx > wy) ? wx : wy;
        } else { ++empty; }
      }
      Row(L"     D48 几何：静止(名称中心−图标中心)=" + std::to_wstring(sOff) +
          L" 形变=" + std::to_wstring(mOff) + L" 差=" + std::to_wstring(geoDelta) +
          L" ｜ 像素诊断：dx=" + std::to_wstring(wx) + L" dy=" + std::to_wstring(wy) +
          L"（含玻璃高光污染，仅参考）");
      Row(L"     D48 文字相对图标的偏移（原点无关）：静止 dx=" + std::to_wstring(wx) +
          L" dy=" + std::to_wstring(wy) + L" 最大=" + std::to_wstring(worst) + L"px" +
          L" ｜ 静止帧(文字−图标)=(" + std::to_wstring(ax) + L"," + std::to_wstring(ay) +
          L") n=" + std::to_wstring(an) + L" ｜ 形变帧=(" + std::to_wstring(bx) + L"," +
          std::to_wstring(by) + L") n=" + std::to_wstring(bn));
      // ---- 2026-10-31：判据换成几何（阈值 0.5px）----
      //   两条一起断言，因为它们管的是两件不同的事：
      //     ① `geoAbs` —— **名称有没有正对图标**（用户一直在说的"文字偏移"）。
      //        旧判据完全不覆盖这条：它只比"两帧之差"，两帧一起偏也不会红。
      //     ② `geoDelta` —— 两条绘制路径（形变 / 静止）的端点口径是否一致（D48 原意）。
      //   0.5px 的余量留给"图标尺寸在 t=0.99 时比终态小 0.3px"这一项（isz 与 iconPx 的差
      //   在 `*_off = 名称中心 − 图标中心` 里恰好抵消，理论值 0；留余量防浮点/DPI 抖动）。
      Check(L"D48 名称轴向对准图标 + 形变末帧与静止态同口径（各 ≤0.5px）",
            okS && okM && boxS && boxM && geoAbs <= 0.5f && geoDelta <= 0.5f,
            L"静止偏移=" + std::to_wstring(sOff) + L" 形变偏移=" + std::to_wstring(mOff) +
                L" 差=" + std::to_wstring(geoDelta) + L" | 取框=" +
                std::to_wstring(boxS ? 1 : 0) + std::to_wstring(boxM ? 1 : 0) +
                L"（名称框中心 − 图标框中心；0 = 正对）");
      // ---- 2026-10-31：像素质心**降级为诊断**（不再 Check）----
      //   为什么可以降级（不是"为了变绿而删判据"）：
      //     · 它测的量是"全帧近白像素重心 − 全帧高饱和像素重心"，
      //       而玻璃**镜面环高光**同样是近白像素、且随容器轮廓逐帧移动
      //       ⇒ 它根本分离不出"文字"，同一份正确几何也稳定读出 2.5px（本轮两次实测
      //       2.5147 / 2.500996，全部为假差）。
      //     · 它原意要保证的两件事，几何断言都覆盖了**而且更强**：
      //       ① 名称正对图标 → `geoAbs`（旧判据测不到，两帧一起偏它照样绿）；
      //       ② 两条路径端点同口径 → `geoDelta`。
      //   保留这一行打印是为了留趋势：若哪天这个数突然跳变（远超 2.5），说明容器轮廓或
      //   高光的分布变了，值得看一眼。
      Row(L"     D48 像素诊断（含高光污染，仅参考）：dx=" + std::to_wstring(wx) +
          L" dy=" + std::to_wstring(wy) + L" 有效格=" + std::to_wstring(pairs) +
          L" 空=" + std::to_wstring(empty));
    }

    // ---- D43：**终点画面**保真（用户：「收缩时会到一个大小后立刻变成一格大小，中间无过程」）----
    //   ⚠⚠ 为什么必须单列这一条（此前**完全没有**这类断言 ⇒ 该缺陷一路绿）：
    //     D38/D39 只断言了**窗口矩形**的端点保真（GrowRect(0)==from 等），
    //     而"动画末帧"与"静止态"的**画面**是两条不同代码路径画出来的：
    //       动画末帧 → Renderer 的形变路径（morphSingleContent）
    //       静止态   → Renderer 的 RenderPass 静止分支
    //     两条路径各画一遍"同一个终点"，**没有任何断言比对它们** ⇒ 一旦某条改了就硬切。
    //   实测（修复前）：末帧 opaque 62x83 vs 95x95（铺满），内容高单帧 +37px、白字 2 vs 125。
    //   判据（逐字节，最强形式）：把"形变路径在 t→0 的那一帧"与"静止收起态"**逐像素比**。
    //     · 用 p=0.001（形变路径能取到的最小正进度）逼出"终点帧"；
    //     · 静止帧用 expandProgress=1 + 未提供 viewportOverride（走 RenderPass 静止分支）。
    //   ⚠ 容差 0：这是"同一终点"的硬契约，不是"差不多"。实测修复后**差异 0 像素**。
    {
      RenderSurface a, b;
      // ⚠⚠ 采样点 = **p=0.03**，这个数字由三条约束同时夹出来（我前后写错四版，
      //   每版都被门禁 0 抓出，如实留痕 —— "断言看起来对、实际测不到目标"是本项目最贵的错误）：
      //     版一：未先 SetExpanded(true) ⇒ in.collapsed=true 走静止分支，压根没进形变路径；
      //     版二：以为收起端 = p≈0（那是**两趟路径**的收起端，见下）；
      //     版三：拿**画布尺寸**当判据 ⇒ 画布由窗口决定、两端本来一致，测不出容器差异；
      //     版四：p=0.005 落在 `p <= 0.02` 的**旧两趟路径**里 ⇒ D43 收敛代码根本没执行；
      //     版五：p=0.998 —— 本 fixture **没有动画在跑**，故 `morphReversed=false`、
      //           `pc = p`，于是 p=0.998 得到的是 **morphT≈1 = 展开端**（实测足迹 274x274）。
      //   正确姿势（三条缺一不可）：
      //     ① 先 SetExpanded(true) 并等动画停（否则走静止分支）；
      //     ② growAnimForTest_ = true（强制走形变路径，与产品同一条）；
      //     ③ **0.02 < p ≪ 1**：既越过单趟路径的门槛，又让 `pc = p` 落在**收起端附近**
      //        （本 fixture 无动画 ⇒ morphReversed=false ⇒ pc=p；产品的收起末帧是
      //         morphReversed=true 时 p→1 ⇒ pc→0，两者等价于"pc 很小"）。
      //       取 0.03 ⇒ 容器已收敛 97%，与静止态的差在 ~1px 量级；
      //       而**结构性不连续**（容器压根不收敛 ⇒ 铺满 95x95）会差 ~33px ⇒ 必被容差 3 抓住。
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.SetGrowAnimForTest(true);   // 强制 RenderToSurface 走形变路径（与产品同一条）
      const bool gotA = widget.RenderToSurface(0.03, &a);   // 单趟路径、收起端附近
      // 静止收起态：关掉 growAnim + expanded=false ⇒ 走 RenderPass 静止分支
      widget.SetGrowAnimForTest(false);
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const bool gotB = widget.RenderToSurface(1.0, &b);
      // 恢复现场（后续段落假设处于"已展开"状态）
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      // 逐像素差（仅作诊断打印；两帧画布尺寸不同则无意义，置 -1）
      long long diffPx = -1;
      if (gotA && gotB && a.bgra.size() == b.bgra.size()) {
        diffPx = 0;
        for (size_t i = 0; i < a.bgra.size(); ++i) {
          if (a.bgra[i] != b.bgra[i]) ++diffPx;
        }
      }
      // ---- D43：真正判据是**内容足迹**（不透明像素包围盒），不是画布尺寸 ----
      //   ⚠⚠ 我第三版用画布尺寸比，结果"容器不收敛"仍测不出（门禁 0 抓到）：
      //     画布由**窗口**决定，而窗口尺寸两端本来就一致（96x95 vs 95x95）⇒ 与容器无关。
      //     用户报的缺陷恰恰是"**容器铺满 vs 块**"，必须直接量容器足迹。
      auto opaqueBox = [](const RenderSurface& s, int* l, int* t, int* r, int* b, long long* n) {
        *l = s.w; *t = s.h; *r = -1; *b = -1; *n = 0;
        for (int y = 0; y < s.h; ++y) {
          for (int x = 0; x < s.w; ++x) {
            if (s.bgra[(size_t)((size_t)y * (size_t)s.w + (size_t)x) * 4 + 3] > 20) {
              ++(*n);
              if (x < *l) *l = x;
              if (y < *t) *t = y;
              if (x > *r) *r = x;
              if (y > *b) *b = y;
            }
          }
        }
      };
      int al = 0, at = 0, ar = 0, ab = 0, bl = 0, bt = 0, br = 0, bb = 0;
      long long an = 0, bn = 0;
      if (gotA) opaqueBox(a, &al, &at, &ar, &ab, &an);
      if (gotB) opaqueBox(b, &bl, &bt, &br, &bb, &bn);
      // 足迹四边差（修复前：末帧铺满 95x95、静止 62x83 ⇒ 各边差 13~33px）
      const int gapL = gotA && gotB ? (al > bl ? al - bl : bl - al) : 9999;
      const int gapT = gotA && gotB ? (at > bt ? at - bt : bt - at) : 9999;
      const int gapR = gotA && gotB ? (ar > br ? ar - br : br - ar) : 9999;
      const int gapB = gotA && gotB ? (ab > bb ? ab - bb : bb - ab) : 9999;
      const int worst = (gotA && gotB)
          ? ((gapL > gapT ? gapL : gapT) > (gapR > gapB ? gapR : gapB)
                 ? (gapL > gapT ? gapL : gapT)
                 : (gapR > gapB ? gapR : gapB))
          : 9999;
      // ---- 判据与容差（两个实测值把它夹出来，**不是拍脑袋**）----
      //   · 正常（D43 已修）：4 边差 = **1/3/3/3**（实测）。
      //     残余来自两处：① 本 fixture 无动画 ⇒ p=0.03 时窗口 96x96，而静止态 95x95（差 1px）；
      //     ② 容器在 tt=0.03 处收敛 97%（非 100%）⇒ 再差 ~2px。二者都**不是**结构性不连续。
      //   · 缺陷（P1：容器不收敛、恒铺满）：足迹 ≈ 96x96 而静止态 62x83 ⇒ 边差 **13~33px**（实测）。
      //   ⇒ 阈值 **8px** 落在两者之间，两侧各有 ≥2.6x 的余量；
      //     既不会因那 3px 的正常残余误报，也不可能放过 33px 的结构性硬切。
      //   ⚠ 画布尺寸只作诊断打印、**不作判据**：它由窗口决定（p=0.03 时 96~97px vs 静止 95px），
      //     与"容器是否收敛"无关 —— 版三就是拿它当判据才测不出缺陷的。
      Check(L"D43 形变路径收起端足迹 == 静止收起态（容器不再'铺满→块'硬切）",
            gotA && gotB && worst <= 8,
            L"形变画布=" + std::to_wstring(a.w) + L"x" + std::to_wstring(a.h) +
                L" 足迹=(" + std::to_wstring(al) + L"," + std::to_wstring(at) + L")-(" +
                std::to_wstring(ar) + L"," + std::to_wstring(ab) + L") n=" +
                std::to_wstring(an) + L" | 静止画布=" + std::to_wstring(b.w) + L"x" +
                std::to_wstring(b.h) + L" 足迹=(" + std::to_wstring(bl) + L"," +
                std::to_wstring(bt) + L")-(" + std::to_wstring(br) + L"," +
                std::to_wstring(bb) + L") n=" + std::to_wstring(bn) + L" 四边差=" +
                std::to_wstring(gapL) + L"/" + std::to_wstring(gapT) + L"/" +
                std::to_wstring(gapR) + L"/" + std::to_wstring(gapB) +
                L" 逐像素差=" + std::to_wstring(diffPx) +
                L"（容差 8px：正常残余实测 1/3/3/3；缺陷态实测 13~33px）");

      // ---- D49：**容器矩形**本身是否一致（不只比足迹）----
      //   起因：我此前声称"静止收起态的容器是 `layout.icon`（块∪标签的紧包围盒 62x83），
      //   而形变路径收敛到 `collapsedIconRect`（块 60x60）⇒ 两者不是同一个矩形"。
      //   ⚠ 那个 62x83 其实是**不透明像素足迹**（= 块 ∪ 标签，标签画在块下方），
      //     **不是容器矩形** —— 我把"足迹"当成了"容器"，属推断而非实测。
      //   ⇒ 这里直接读**两条路径各自的容器审计矩形**来判定，不再靠足迹反推。
      {
        widget.SetGrowAnimForTest(true);
        widget.rendererForTest().ResetFrameAudit();
        RenderSurface fA;
        const bool okA = widget.RenderToSurface(0.03, &fA);     // 形变路径收起端
        const auto caA = widget.rendererForTest().morphContainerAuditForTest();
        widget.SetGrowAnimForTest(false);
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        widget.rendererForTest().ResetFrameAudit();
        RenderSurface fB;
        const bool okB = widget.RenderToSurface(1.0, &fB);      // 静止收起态
        const auto caB = widget.rendererForTest().morphContainerAuditForTest();
        widget.SetExpanded(true);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
        const bool have = okA && okB && caA.valid && caB.valid;
        const int dL = have ? (int)std::lround(std::fabs(caA.l - caB.l)) : 9999;
        const int dT = have ? (int)std::lround(std::fabs(caA.t - caB.t)) : 9999;
        const int dR = have ? (int)std::lround(std::fabs(caA.r - caB.r)) : 9999;
        const int dB = have ? (int)std::lround(std::fabs(caA.b - caB.b)) : 9999;
        int dw = dL; if (dT > dw) dw = dT; if (dR > dw) dw = dR; if (dB > dw) dw = dB;
        Row(L"     D49 容器矩形：形变收起端=(" + std::to_wstring((int)caA.l) + L"," +
            std::to_wstring((int)caA.t) + L")-(" + std::to_wstring((int)caA.r) + L"," +
            std::to_wstring((int)caA.b) + L") 静止=(" + std::to_wstring((int)caB.l) + L"," +
            std::to_wstring((int)caB.t) + L")-(" + std::to_wstring((int)caB.r) + L"," +
            std::to_wstring((int)caB.b) + L") 最大边差=" + std::to_wstring(dw) + L"px");
        // 容差 6px，依据是**实测分解**（不是拍脑袋）：
        //   · 形变端在 p=0.03 采样 ⇒ 窗口 96x96，而静止态 95x95（差 1px）；
        //     容器按"窗口/viewport"比例映射 ⇒ 约 1px；
        //   · 容器在 tt=0.03 处只收敛 97%（非 100%）⇒ 3% x (95-60) ≈ 1px；
        //   · 两端各自 lround/ceil ⇒ 再 ~1px。合计 ~4px（实测 1/3/3/4）。
        //   而"两条路径根本不是同一个矩形"会差 **20px 以上**（例如 60 宽 vs 95 宽的标签槽位）
        //   ⇒ 阈值 6px 两侧余量都够，能区分"同源 + 采样残差"与"压根不同源"。
        Check(L"D49 形变收起端容器矩形 ≈ 静止收起态容器矩形（两条路径同源，≤6px）",
              have && dw <= 6,
              L"最大边差=" + std::to_wstring(dw) + L"px（L" + std::to_wstring(dL) + L" T" +
                  std::to_wstring(dT) + L" R" + std::to_wstring(dR) + L" B" +
                  std::to_wstring(dB) + L"）形变端=" + std::to_wstring(caA.valid ? 1 : 0) +
                  L" 静止端=" + std::to_wstring(caB.valid ? 1 : 0) +
                  L"（实测正常 1/3/3/4；不同源会 ≥20px）");
      }
    }

    // ---- (g) KI-128 对照：形变期**内容缩放模型**三选一，用真实渲染器出帧供人工复核 ----
    // 用户实测反馈「过渡过程中会出现抽动还有压缩」，并推测是"放大后与网格不匹配"。
    // 真机几何实测（tools/recheck/mock-morph-scale-models.py 的几何诊断）：现状是**逐轴铺满**，
    //   块趟在 p=25% 被纵向拉伸 +25%、面板趟被压扁 −15%，两趟同时可见 ⇒ "抖 + 挤"。
    // 本段把三种模型各渲一组真实帧（Fill=产品现状 / Contain=等比取小 / Cover=等比取大），
    //   落到 out 目录供拼图对照 —— **产品默认仍是 Fill**，这里只是出对照件（不改行为）。
    {
      struct ModeCase { const wchar_t* tag; mf::RenderInput::MorphScale mode; };
      const ModeCase modes[] = {
          {L"fill", mf::RenderInput::MorphScale::Fill},
          {L"contain", mf::RenderInput::MorphScale::Contain},
          {L"cover", mf::RenderInput::MorphScale::Cover},
      };
      const double mps[] = {0.10, 0.15, 0.20, 0.25, 0.30};
      widget.SetGrowAnimForTest(true);
      std::wstring sum;
      for (const ModeCase& mc : modes) {
        widget.SetMorphScaleForTest(mc.mode);
        for (double p : mps) {
          RenderSurface f;
          if (!widget.RenderToSurface(p, &f)) continue;
          wchar_t nm[80]{};
          swprintf_s(nm, L"morphscale-%s-p%03d.png", mc.tag, (int)(p * 100 + 0.5));
          Renderer::SavePng(dir + L"\\" + nm, f);
          if (p == 0.25) {
            long long op = 0;
            for (size_t i = 3; i < f.bgra.size(); i += 4) { if (f.bgra[i] > 8) ++op; }
            sum += std::wstring(mc.tag) + L"@" + std::to_wstring(f.w) + L"x" + std::to_wstring(f.h) +
                   L"(op=" + std::to_wstring(op) + L") ";
          }
        }
      }
      widget.SetMorphScaleForTest(mf::RenderInput::MorphScale::Contain);   // 复原产品默认（KI-128 后为 Contain）
      widget.SetGrowAnimForTest(false);
      Row(L"     KI-128 三模型对照帧已落盘（morphscale-*.png）· p=25% 实测：" + sum);
    }

    // ---- (h) KI-177（D56 · D55 复检整改）：原「KI-128 B 对照：单一内容趟 on/off」段**已删除** ----
    //   它当年是给"两趟重影是否消失"留目视证据的；两趟复合路径已整体删除（该开关恒真、不可达），
    //   所以 on/off 对照不再有意义，其唯一断言（"12 张帧落盘"）也一并删除。
    //   证据留档：历史对照帧 `morphsingle-{on,off}-p*.png` 与 D55 复检的判定见
    //   known-issues §49 KI-177 与 docs/evidence/D55-recheck-report-20261016.md。

    // ---- (i) KI-179 / KI-288：动画中途 WM_PAINT 的**契约**（2026-11-03 反过来了）----
    //   旧判据（D54/KI-179）要求"WM_PAINT 必须按**当前进度**重绘，不得画终态 1.0"。
    //   ⚠ 2026-11-03 修订：那条判据把"每帧渲染两遍"固化成了正确行为 —— 用户上报的
    //     "打开动画强烈抖动"根因就在这儿：自走循环的 Tick 刚提交过同一帧，WM_PAINT 又整帧
    //     渲染 + 再提交一遍，而且卡在 `DwmFlush()` 之后 / 下一次采样之前 ⇒ 采样相位后移
    //     ⇒ 该帧显示两个刷新周期。
    //   ⇒ 现契约：**动画期 WM_PAINT 只 ValidateRect，一次内容渲染都不做**（分层窗/DComp 窗的
    //     画面完全由我们提交的位图提供，WM_PAINT 不承担出图职责）。
    //   判别力（照 KI-102 纪律：记账点必须与被测行为同源）：
    //     用"动画期收到 / 跳过"这对计数（`paintDuringAnimCount_` / `paintSkippedDuringAnim_`），
    //     断言两者**相等且 ≥1**。单个数写在跳过分支里会恒为 0（死代码 = 假绿）——本轮
    //     第一版就这么写过，被本断言当场抓出；成对之后，谁把 `UpdateLayeredContent` 挪回
    //     return 之前、或删掉那个 return，两半就对不上 ⇒ 必红。
    //   驱动方式仍是**真实消息路径**（`SetExpanded` → 自走循环泵消息），只投递 WM_PAINT，
    //     不注入系统级输入（桌面注入安全约束）。
    {
      // 先回到"完全展开"的稳定态（与 D44/D54 段落同一纪律：不带着上一段的动画跑）
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.ResetFrameStats();   // KI-179 的两个计数与节拍计数同源清零

      auto pumpOnce = [&]() {
        MSG m{};
        if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
          TranslateMessage(&m);
          DispatchMessageW(&m);
        } else {
          // 与真实消息循环的 GetMessage 等价；超时只作兜底（不能用短超时，见 D44 段的实测教训）
          MsgWaitForMultipleObjects(0, nullptr, FALSE, 1000, QS_ALLINPUT);
        }
      };

      const bool started = widget.SetExpanded(false);        // 收起动画（真实路径，契约 360ms）
      int posted = 0;
      if (started) posted = widget.PostPaintForTest() ? 1 : -1;   // 动画一开始就投一条 WM_PAINT
      bool got = false;
      double pp = -1.0;
      const DWORD t0 = GetTickCount();
      while (started && GetTickCount() - t0 < 6000) {
        pumpOnce();
        // ---- D57：读**产品锁存**的那一次，而不是"派发返回时再看 animating()" ----
        //   D57 之后帧循环可能在一次 `DispatchMessage` 里跑完整段动画 ⇒ 旧判据
        //   （`widget.animating() && paintHandled>0`）必然为假（实测 "动画期间读到=0"）。
        //   锁存发生在 WM_PAINT 处理的**那一刻**（同一变量既用于重绘又用于记账），
        //   因此仍然满足原判据的意图："这次重绘确实发生在动画中途"。
        //   ⚠ 动画结束后系统补发的那次 WM_PAINT 不会写进锁存（wasRunning=false）⇒ 不会假红。
        if (posted == 1 && widget.paintDuringAnimForTest()) {
          pp = widget.paintProgressDuringAnimForTest();
          got = true;
          break;
        }
        if (posted != 0 && !widget.animating()) break;
      }
      Check(L"KI-288 动画期 WM_PAINT 只 ValidateRect、不重绘内容（否则每帧渲染两遍 ⇒ 抖动）",
            got && widget.paintDuringAnimCountForTest() > 0 &&
                widget.paintDuringAnimCountForTest() == widget.paintSkippedDuringAnimForTest(),
            L"动画已启动=" + std::to_wstring(started ? 1 : 0) + L" 投递=" + std::to_wstring(posted) +
                L" 动画中收到=" + std::to_wstring(got ? 1 : 0) + L" WM_PAINT 处理次数=" +
                std::to_wstring(widget.paintHandledForTest()) + L" 动画期收到=" +
                std::to_wstring(widget.paintDuringAnimCountForTest()) + L" 跳过重绘=" +
                std::to_wstring(widget.paintSkippedDuringAnimForTest()) + L"（必须相等且 ≥1）收到时的进度=" +
                std::to_wstring(pp));
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }   // 收尾：别把动画留给下一段
    }
  }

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
  Row(L"\n## D32 方形口径：长名称不越出格底（单行省略号）");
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
    Check(L"长名称帧渲染成功（判据有效）", rendered, L"");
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
      Check(L"长名称不越出格底（格底以下 10px 无文字像素）", bleed == 0,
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
  Row(L"\n## ⑦e 形变期内外缩放同步（外框 vs 内容）");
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
    Row(L"     终态基准：外框 " + std::to_wstring(fwEnd) + L"x" + std::to_wstring(fhEnd) +
        L"px，图标间距 " + std::to_wstring((int)(pitchEnd + 0.5)) + L"px");

    // ---- 归因用：把**渲染器那一侧**的尺度算式重算一遍（与 Renderer.cpp 的 contentXf 同式）----
    //   为什么要这一段：上面的 P_icon/P_frame 只能说明"不同步"，不能说明"哪一侧不对"。
    //   ⚠⚠ 首版这里踩了**夹具失真**（当场自纠）：P_frame 取的是"实测外框 / 终态外框"，而
    //      外框来自**动画器实时驱动**的窗口尺寸，内容却由 `RenderToSurface(p)` 的**覆盖进度**驱动
    //      —— 两者是**不同来源的进度**（各差几帧），于是"不同步"里混进了夹具的分叉。
    //   ⇒ 现在改成**同一来源**：内容用覆盖进度 p，外框也用 p 按 `GrowRect` 的**等比口径**
    //      推算（`s = s0 + (1−s0)·p`，s0 = min(w0/w1,h0/h1)），再与真渲染画面量到的外框对照。
    //      这样"实测外框 ≈ 推算外框"本身就是一条**接线断言**（证明画面确实按 p 驱动）。
    Row(L"     归因：外框按 GrowRect 等比口径由同一 p 推算（w1·s，s = s0+(1−s0)p）；"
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
    Row(L"     " + trace);
    Row(L"     说明：p ≤ 0.02 为端点保真区（渲染器刻意走两趟、画面即收起态本身），不参与本判据；共排除 " +
        std::to_wstring(skipped) + L" 帧 —— 排除数如实报出，避免看起来全绿");
    if (sampled < 4) {
      Row(L"     [SKIP] 有效采样不足（" + std::to_wstring(sampled) + L" 帧），本条不构成结论");
    } else {
      Check(L"形变期内外缩放同步（**外框尺度 == 内容尺度**，容差 ±0.06）", desync == 0,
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
  Row(L"\n## 收起动画（内容逐帧缩回，非一帧跳完）");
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
    Check(L"收起动画：**开头**内容仍在展开态附近（不是第一帧缩到最小）",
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
    Check(L"收起动画：中途内容尺寸**严格介于**展开与收起之间（不是一帧跳完）",
          midW > cw && midW < ew && midH > ch && midH < eh,
          L"收起=" + std::to_wstring(cw) + L"x" + std::to_wstring(ch) + L" 中途=" +
              std::to_wstring(midW) + L"x" + std::to_wstring(midH) + L" 展开=" +
              std::to_wstring(ew) + L"x" + std::to_wstring(eh));
    Check(L"收起动画：结束后窗口 == 收起态包围盒",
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
      while (widget.animating() && fr < 300) {
        if (widget.TickAnimation()) {
          // KI-290：轨迹要画**内容**（窗口已恒定），否则整段轨迹是一串相同值、诊断失效
          const RECT r = widget.AnimatedRectForTest(widget.animatorForTest().progress());
          const int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
          if (fr > 0) {
            const long long d = llabs((long long)cx - ((long long)prev.left + prev.right) / 2) +
                                llabs((long long)cy - ((long long)prev.top + prev.bottom) / 2);
            if (d > jump) jump = d;
          }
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
      Row(L"     收起轨迹：展开=" + RectStr(weTr) + L" → 末帧=" + RectStr(prev));
      Row(L"     " + tr);
      Row(L"     相邻帧窗口中心位移最大值=" + std::to_wstring(jump) +
          L"px（远大于每帧应有位移 ⇒ 有跳）");
      Check(L"收起：轨迹帧数 ≥3（诊断有效）", fr >= 3, L"frames=" + std::to_wstring(fr));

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
        Check(L"D38 端点保真：GrowRect(0) == 收起态（逐值）",
              g0.left == wc.left && g0.top == wc.top && g0.right == wc.right &&
                  g0.bottom == wc.bottom,
              L"GrowRect(0)=" + RectStr(g0) + L" 收起=" + RectStr(wc));
        Check(L"D38 端点保真：GrowRect(1) == 展开态（逐值）",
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
        Check(L"D53 端点**可达**：GrowRect(0.001) 已贴近收起端（等比式能达到端点）",
              d0w <= 2 && d0h <= 2,
              L"ε处=" + RectStr(e0) + L" 收起=" + RectStr(wc) + L" 差=" +
                  std::to_wstring(d0w) + L"," + std::to_wstring(d0h) +
                  L"（要求 ≤2px；非正方形展开端会在这里报红 —— 见 KI-169）");
        Check(L"D53 端点**可达**：GrowRect(0.999) 已贴近展开端",
              d1w <= 2 && d1h <= 2,
              L"1−ε处=" + RectStr(e1) + L" 展开=" + RectStr(we) + L" 差=" +
                  std::to_wstring(d1w) + L"," + std::to_wstring(d1h) + L"（要求 ≤2px）");
        // ② 末段连续：末帧尺寸与收起态的差必须很小（原 bug 是差 34px 宽）
        const int prevW = prev.right - prev.left, prevH = prev.bottom - prev.top;
        const int dw = (prevW > cw) ? (prevW - cw) : (cw - prevW);
        const int dh = (prevH > ch) ? (prevH - ch) : (ch - prevH);
        Check(L"D38 收起末帧已接近收起态（末段连续，不是'停住后硬跳'）",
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
        Check(L"D53 过冲**外推**：p=1.0152 的窗口必须大于终态（过冲真的上屏）",
              ovW > weW && ovH > weH,
              L"p=1.0152=" + std::to_wstring(ovW) + L"x" + std::to_wstring(ovH) + L" 终态=" +
                  std::to_wstring(weW) + L"x" + std::to_wstring(weH) +
                  L"（旧实现在这里恒等 —— 过冲被 `p>=1 return to` 吃掉）");
      }
    }
  }

  // ================= ⑧ KI-232/233/234 鼠标交互响应（2026-10-27 用户上报「鼠标交互不灵敏」） =================
  //   三条都是**鼠标上根本没有这条路**的契约缺口（设计-v6 §3/§5 有明文，产品只实现了键盘那一半），
  //   全部用**真实消息路径**验证（PostMessage 到本窗口 + 就地泵；不注入系统级输入，附录 C 第 1 条）。
  //   ⚠ 不放在前面几段里，是因为它们要改"网格/条目数"，会影响后面定序截图的尺寸判据。
  Row(L"\n## 鼠标交互响应（单击启动 / 滚轮翻页 / 标签命中）");
  {
    const HWND h = widget.hwnd();
    auto pump = [&](int ms) {
      const DWORD t0 = GetTickCount();
      while (GetTickCount() - t0 < (DWORD)ms) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
          TranslateMessage(&m);
          DispatchMessageW(&m);
        }
        Sleep(4);
      }
    };
    auto lParamFor = [](POINT sc, HWND hwnd) -> LPARAM {
      POINT c = sc;
      ScreenToClient(hwnd, &c);
      return (LPARAM)(((unsigned short)(unsigned short)c.y << 16) | (unsigned short)c.x);
    };

    widget.SetGrid(mf::GridSpec{3, 3});
    {
      std::vector<mf::FolderWindow::Item> items18;
      for (int i = 0; i < 18; ++i) {
        mf::FolderWindow::Item it;
        it.name = L"条目 " + std::to_wstring(i);
        it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
        items18.push_back(it);
      }
      widget.SetItems(std::move(items18));
    }
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.RelayoutAndRedraw();
    pump(30);

    // ① KI-232：单击条目 = 启动（设计-v6 §3「网格里单击任意项直接启动」/ §5「单击即启动」）
    //   修前这一击落到 `CommitInternalDrag` 的「未移动（按点击处理）」分支 —— 该分支只写日志、
    //   什么都不做 ⇒ 鼠标点条目 100% 无反应（启动只存在于键盘 Enter / 1-9）。
    {
      const int cell = 2;
      const RECT cr = widget.layout().cells[cell];
      const POINT c{cr.left + (cr.right - cr.left) / 2, cr.top + (cr.bottom - cr.top) / 2};
      PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor(c, h));
      pump(30);
      PostMessageW(h, WM_LBUTTONUP, 0, lParamFor(c, h));
      pump(60);
      Check(L"KI-232 单击条目 → 启动（落点就是被点的那一项）",
            widget.lastLaunchedItemIndex() == cell,
            L"lastLaunched=" + std::to_wstring(widget.lastLaunchedItemIndex()) + L" 期望=" +
                std::to_wstring(cell) + L"（-1 = 没启动，即修前行为）");
    }

    // ② KI-233：纵向滚轮 = 翻页（设计-v6 §3「翻页交互①」）
    //   修前 WndProc **没有 WM_MOUSEWHEEL 分支**，滚轮直接落到 DefWindowProc ⇒ 面板上滚轮无效。
    {
      const int before = widget.page();
      const bool multi = widget.pageCount() > 1;
      PostMessageW(h, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(-WHEEL_DELTA)), 0);
      pump(330);   // 翻页动画 220ms（+ 余量）
      Check(L"KI-233 滚轮向下 → 下一页（修前无 WM_MOUSEWHEEL 分支）",
            multi && widget.page() == before + 1,
            L"pageCount=" + std::to_wstring(widget.pageCount()) + L" page=" +
                std::to_wstring(before) + L"→" + std::to_wstring(widget.page()) +
                L"（pageCount=1 时本用例不成立）");
    }

    // ③ KI-234：收起态点**标签**（块下方的名字）也算点图标
    //   窗口矩形 = 块 ∪ 标签，而命中区修前只认 `layout_.icon` ⇒ 名字带是纯死区（无展开/无拖动/无日志）。
    {
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.RelayoutAndRedraw();
      const RECT lab = widget.layout().labelRect;
      const POINT p{lab.left + (lab.right - lab.left) / 2, lab.top + (lab.bottom - lab.top) / 2};
      const mf::FolderWindow::HitPart hp = widget.HitTestPart(p);
      Check(L"KI-234 收起态点标签（块下方）→ 命中图标块（修前是死区）",
            hp == mf::FolderWindow::HitPart::IconTile,
            L"点=(" + std::to_wstring(p.x) + L"," + std::to_wstring(p.y) + L") label=" + RectStr(lab) +
                L" 命中=" + std::to_wstring((int)hp));
    }
  }

  // ================= ⑨ KI-231① 生长动画期点击条目（策略 + 真实消息） =================
  //   背景：`HitTestPart` 在动画期只认 Panel（KI-194）⇒ 展开那 500ms 里点条目**什么都不发生**，
  //   用户感知是"点了没反应"（KI-231①）。修法是"按终态几何解格子 → 排队 → 动画落定那一帧执行"。
  //   两段：① 策略纯函数（确定性，四条）；② 真实消息路径（结果判据对"排队"与"没排队"都成立，
  //   所以不因机器快慢而假红；明细里附兑现次数，供人工确认走的是哪条路）。
  Row(L"\n## ⑨ KI-231①：生长动画期点击条目（排队到落定）");
  {
    const bool q = mf::FolderWindow::ShouldQueueClickDuringGrow(
        /*expanded=*/true, /*running=*/true, mf::AnimKind::Expand, /*progress=*/0.80);
    Check(L"KI-231① 策略：展开中 80% ⇒ 排队", q, L"got=" + std::to_wstring((int)q));
    const bool qEarly = mf::FolderWindow::ShouldQueueClickDuringGrow(true, true,
                                                                    mf::AnimKind::Expand, 0.20);
    Check(L"KI-231① 策略：展开中 20%（格位还没对齐）⇒ 不排队", !qEarly,
          L"got=" + std::to_wstring((int)qEarly));
    const bool qCollapse = mf::FolderWindow::ShouldQueueClickDuringGrow(true, true,
                                                                       mf::AnimKind::Collapse, 0.80);
    Check(L"KI-231① 策略：收起动画期 ⇒ 不排队", !qCollapse, L"got=" + std::to_wstring((int)qCollapse));
    const bool qIdle = mf::FolderWindow::ShouldQueueClickDuringGrow(true, false,
                                                                   mf::AnimKind::Expand, 1.0);
    Check(L"KI-231① 策略：静止态 ⇒ 不排队（走普通单击路径）", !qIdle,
          L"got=" + std::to_wstring((int)qIdle));

    // ② 真实消息：展开 → 动画中（不等它结束）点第 4 格 → 落定后必须启动第 4 项
    const HWND h2 = widget.hwnd();
    auto pump2 = [&](int ms) {
      const DWORD t0 = GetTickCount();
      while (GetTickCount() - t0 < (DWORD)ms) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
          TranslateMessage(&m);
          DispatchMessageW(&m);
        }
        Sleep(4);
      }
    };
    auto lParamFor2 = [](POINT sc, HWND hwnd) -> LPARAM {
      POINT c = sc;
      ScreenToClient(hwnd, &c);
      return (LPARAM)(((unsigned short)(unsigned short)c.y << 16) | (unsigned short)c.x);
    };
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    // ⚠ 前面的 KI-233 把页面翻到了第 2 页 ⇒ 这里必须先回到第 1 页，否则"第 4 格"是全局第 13 项
    //   （实测踩到：断言报 lastLaunched=13 期望=4 —— 不是产品错，是夹具没定页）
    widget.SetPage(0);
    widget.RelayoutAndRedraw();
    const int cell = 4;
    const RECT cr = widget.layout().cells[cell];
    const POINT pc{cr.left + (cr.right - cr.left) / 2, cr.top + (cr.bottom - cr.top) / 2};
    const int beforeIdx = widget.lastLaunchedItemIndex();
    widget.SetExpanded(true);
    // 让动画跑到中后段（不泵消息 ⇒ 帧循环不会被 kick 提前拉起来，见下方说明）
    Sleep(230);
    widget.TickAnimation();
    const bool stillAnimating = widget.animating();
    PostMessageW(h2, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor2(pc, h2));
    PostMessageW(h2, WM_LBUTTONUP, 0, lParamFor2(pc, h2));
    pump2(700);   // 让帧循环跑完并兑现
    Check(L"KI-231① 生长动画期点第 4 格 → 落定后启动第 4 项（修前：什么都不发生）",
          widget.lastLaunchedItemIndex() == cell,
          L"lastLaunched=" + std::to_wstring(widget.lastLaunchedItemIndex()) + L" 期望=" +
              std::to_wstring(cell) + L" 动画中=" + std::to_wstring((int)stillAnimating) +
              L" 排队兑现=" + std::to_wstring(widget.growClickFlushes()) + L"次 修前值=" +
              std::to_wstring(beforeIdx));
  }

  // ================= B7b-3b/3c（2026-10-28）：气泡（tooltip / 反馈）=================
  //   覆盖什么：① 策略纯函数（四条组合）② 落位纯函数（下方/翻上/夹回）③ **接线**：
  //   悬停 → 600ms → 兑现；启动成功/失败/失效三种反馈文案。
  //   不覆盖什么：气泡**上屏观感**（ULW 窗口在探针里从不 ShowWindow）—— 逐像素正确性由
  //   `--test-render` 的 12 条断言守，观感属人工验收项。
  Row(L"\n## B7b-3b/3c 气泡接线");
  {
    // ① 策略：三条同时成立才弹
    Check(L"气泡策略：展开+静止+已截断 ⇒ 弹",
          mf::FolderWindow::ShouldShowNameTip(true, false, true), L"");
    Check(L"气泡策略：名字没被截断 ⇒ 不弹",
          !mf::FolderWindow::ShouldShowNameTip(true, false, false), L"");
    Check(L"气泡策略：动画中 ⇒ 不弹",
          !mf::FolderWindow::ShouldShowNameTip(true, true, true), L"");
    Check(L"气泡策略：收起态 ⇒ 不弹",
          !mf::FolderWindow::ShouldShowNameTip(false, false, true), L"");

    // ② 落位（纯函数：不建窗口）
    const RECT wa{0, 0, 1920, 1040};
    const RECT anchor{100, 100, 195, 195};   // 95×95 的格子
    const RECT below = mf::BubbleWindow::PlaceFor(anchor, 200, 29, wa, 6);
    const int expLeft = anchor.left + (95 - 200) / 2;
    Check(L"气泡落位：锚点下方居中（与格子留 6px 缝）",
          below.top == anchor.bottom + 6 && std::abs(below.left - expLeft) <= 1 &&
              below.bottom - below.top == 29,
          L"l=" + std::to_wstring(below.left) + L" t=" + std::to_wstring(below.top) + L" 期望l=" +
              std::to_wstring(expLeft) + L" t=" + std::to_wstring(anchor.bottom + 6));
    const RECT anchorLow{800, 1000, 895, 1035};   // 贴工作区底：下方放不下
    const RECT above = mf::BubbleWindow::PlaceFor(anchorLow, 200, 29, wa, 6);
    Check(L"气泡落位：下方放不下 ⇒ 翻到上方",
          above.bottom == anchorLow.top - 6 && above.top >= wa.top,
          L"t=" + std::to_wstring(above.top) + L" b=" + std::to_wstring(above.bottom));
    const RECT anchorRight{1880, 100, 1915, 195};   // 贴右边界
    const RECT clamped = mf::BubbleWindow::PlaceFor(anchorRight, 300, 29, wa, 6);
    Check(L"气泡落位：贴右边界 ⇒ 夹回工作区", clamped.right == wa.right,
          L"r=" + std::to_wstring(clamped.right) + L" 工作区右=" + std::to_wstring(wa.right));

    // ③ 接线：换一批可控条目（第 0 格长名必然截断、第 1 格短名不截断、第 2 格失效）
    {
      std::vector<mf::FolderWindow::Item> its;
      mf::FolderWindow::Item a;
      a.name = L"这是一个非常非常长的程序名字用来判定截断";
      a.entryPath = L"C:\\Windows\\System32\\notepad.exe";
      its.push_back(a);
      mf::FolderWindow::Item b;
      b.name = L"记事本";
      b.entryPath = L"C:\\Windows\\System32\\cmd.exe";
      its.push_back(b);
      mf::FolderWindow::Item c;
      c.name = L"坏条目（不存在）";
      c.entryPath = L"C:\\no\\such\\target.exe";
      c.missing = true;
      its.push_back(c);
      widget.SetItems(std::move(its));
      widget.SetPage(0);
      if (!widget.expanded()) {
        widget.SetExpanded(true);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      }
      widget.RelayoutAndRedraw();
    }
    const RECT wrect = widget.rect();
    const RECT c0 = widget.layout().cells[0];
    const RECT c1 = widget.layout().cells[1];
    const POINT pt0{(c0.left + c0.right) / 2 - wrect.left, (c0.top + c0.bottom) / 2 - wrect.top};
    const POINT pt1{(c1.left + c1.right) / 2 - wrect.left, (c1.top + c1.bottom) / 2 - wrect.top};

    widget.HoverAtForTest(pt0);
    const int tipLong = widget.tooltipCellForTest();
    widget.HoverAtForTest(pt1);
    const int tipShort = widget.tooltipCellForTest();
    Check(L"气泡接线：悬停在被截断的条目上 ⇒ 起待弹提示", tipLong == 0,
          L"tipCell=" + std::to_wstring(tipLong));
    Check(L"气泡接线：悬停在完整名字上 ⇒ 不起提示（且上一格的已撤）", tipShort == -1,
          L"tipCell=" + std::to_wstring(tipShort));

    // ④ 到点兑现：投递**真实的那条** WM_TIMER（走 WndProc 的 kNameTipTimerId 分支）
    //   ⚠ 为什么不等真定时器：探针的"悬停"是合成的（真实光标不在窗口上），
    //     `TrackMouseEvent(TME_LEAVE)` 会在泵消息时送来 WM_MOUSELEAVE ⇒ hoverIndex_ 被清
    //     ⇒ FireNameTip 走"世界变了、撤掉"分支（实测踩到：fire 时 hover=-1、fires=0）。
    //     定时器"会不会真的到点"由 OS 保证、且与既有 5 个定时器共用同一分支，不在这里重复验。
    const int firesBefore = widget.tooltipFireCountForTest();
    widget.HoverAtForTest(pt0);
    const int armedAgain = widget.tooltipCellForTest();
    SendMessageW(widget.hwnd(), WM_TIMER, (WPARAM)mf::FolderWindow::kNameTipTimerId, 0);
    Check(L"气泡接线：定时器到点 ⇒ 兑现一次（文案 = 完整名字）且状态被消费",
          armedAgain == 0 && widget.tooltipFireCountForTest() == firesBefore + 1 &&
              widget.tooltipTextForTest().find(L"非常非常长") != std::wstring::npos &&
              widget.tooltipCellForTest() == -1,
          L"armed=" + std::to_wstring(armedAgain) + L" fires=" +
              std::to_wstring(widget.tooltipFireCountForTest() - firesBefore) + L" 文案=" +
              widget.tooltipTextForTest());

    // ⑤ 反馈（3c）：失效 / 启动失败 / 启动成功 三种文案
    widget.LaunchCell(2, false);   // 失效条目
    const std::wstring fbMissing = widget.feedbackTextForTest();
    widget.SetLaunchHook([](const mf::b5::Item&, bool) { return false; });
    widget.LaunchCell(1, false);
    const std::wstring fbFail = widget.feedbackTextForTest();
    widget.SetLaunchHook([](const mf::b5::Item&, bool) { return true; });
    widget.LaunchCell(1, false);
    const std::wstring fbOk = widget.feedbackTextForTest();
    Check(L"反馈接线：失效条目 ⇒「目标已不在」", fbMissing.find(L"目标已不在") != std::wstring::npos,
          fbMissing);
    Check(L"反馈接线：启动失败 ⇒「启动失败」", fbFail.find(L"启动失败") != std::wstring::npos, fbFail);
    Check(L"反馈接线：启动成功 ⇒「已启动」", fbOk.find(L"已启动") != std::wstring::npos, fbOk);
  }

  // ================= B7b-4a（2026-10-28）：外投影（窗口留边距）=================
  //   只验**接线**：窗口真的变大了一圈、静止帧画布也跟着变大（否则 ULW 会把窗口缩回去）、
  //   那圈 margin 在命中测试里被当成"面板外部"（设计取舍，不是 bug）。
  //   投影的**像素**（画没画上、有没有压到玻璃）由 `--test-render` 的 5 条断言守。
  Row(L"\n## B7b-4a 外投影接线");
  {
    const RECT bbox = widget.layout().widget;          // 内容包围盒（屏幕坐标）
    widget.SetShadowMarginDip(12);
    const int m = widget.ShadowMarginPx();             // DipToPx(12, dpi)
    const RECT wr = widget.rect();
    Check(L"外投影：窗口 = 内容包围盒 + 2×margin",
          m > 0 && (wr.right - wr.left) == (bbox.right - bbox.left) + 2 * m &&
              (wr.bottom - wr.top) == (bbox.bottom - bbox.top) + 2 * m,
          L"win=" + RectStr(wr) + L" bbox=" + RectStr(bbox) + L" m=" + std::to_wstring(m));

    // 静止帧画布必须同步外扩：ULW 按位图尺寸设窗口，漏了这一条窗口会在静止时被缩回去
    RenderSurface st;
    if (widget.RenderToSurface(1.0, &st)) {
      Check(L"外投影：静止帧画布 = 窗口矩形（ULW 不会把窗口缩回去）",
            st.w == (wr.right - wr.left) && st.h == (wr.bottom - wr.top),
            L"surface=" + std::to_wstring(st.w) + L"x" + std::to_wstring(st.h) + L" win=" +
                std::to_wstring(wr.right - wr.left) + L"x" + std::to_wstring(wr.bottom - wr.top));
      // 环带里必须真的有暗像素（投影画在窗口里，不是在窗口外）
      int dark = 0;
      for (int yy = 0; yy < m; ++yy) {
        for (int xx = m; xx < st.w - m; ++xx) {
          const uint8_t* p = st.Px(xx, yy);
          if (p[3] > 0 && p[0] < 60 && p[1] < 60 && p[2] < 60) ++dark;
        }
      }
      Check(L"外投影：静止帧顶边环带里有投影像素", dark > 100, L"dark=" + std::to_wstring(dark));
    } else {
      Check(L"外投影：静止帧渲染成功", false, L"RenderToSurface 返回 false");
    }

    // 命中：margin 环带里既不是面板、也不是图标块（⇒ 展开态点它 = 点"外面"）
    const POINT ring{widget.rect().left + 2, (bbox.top + bbox.bottom) / 2};
    const FolderWindow::HitPart hp = widget.HitTestPart(ring);
    Check(L"外投影：环带内点击不算面板内部（设计取舍：那圈会吃鼠标）",
          hp == FolderWindow::HitPart::None,
          L"hit=" + std::to_wstring((int)hp));

    widget.SetShadowMarginDip(0);
    const RECT back = widget.rect();
    Check(L"外投影：关掉后窗口回到内容包围盒（margin=0 逐值不变）",
          (back.right - back.left) == (bbox.right - bbox.left) &&
              (back.bottom - back.top) == (bbox.bottom - bbox.top),
          L"win=" + RectStr(back));
  }

  // ================= 补充审计 X-01~X-03（2026-12-21）：窗口交互回归 =================
  //   X-01：真实鼠标消息拖动的位移基准必须是锚点（产品开 10 DIP 外投影时，窗口左上角
  //         与锚点差 (-13,-10)@120dpi；旧代码拿窗口左上角当基准，一拖就跳）。
  //   X-02：WM_DPICHANGED 只能走 ApplyDpiForWindow；系统 suggested 外框不得写进锚点。
  //   X-03：WM_CANCELMODE 取消图标拖动后必须释放捕获（旧代码只清 drag_，捕获残留）。
  Row(L"\n## 补充审计回归：拖动基准 / DPI 锚点 / WM_CANCELMODE 捕获");
  {
    const HWND wh = widget.hwnd();
    auto lpFor = [](POINT sc, HWND hw) -> LPARAM {
      POINT c = sc;
      ScreenToClient(hw, &c);
      return (LPARAM)(((unsigned short)(unsigned short)c.y << 16) | (unsigned short)c.x);
    };
    auto settleCollapsed = [&widget]() {
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    };

    // ---- X-01 ----
    {
      settleCollapsed();
      widget.SetShadowMarginDip(10);   // 与 CreateWidget 的产品口径一致
      widget.RelayoutAndRedraw();
      // 先挪到工作区中部：贴着右缘时 +30px 会被 ClampAnchorToWorkArea 正确夹住，
      // 测到的增量就变成"剩余可移动距离"而不是位移基准本身（首次运行实测被夹成 +20）。
      const RECT wk1 = mf::WorkAreaForPoint(POINT{0, 0});
      widget.MoveTo(wk1.left + 300, wk1.top + 250);
      widget.RelayoutAndRedraw();
      const POINT a0 = widget.anchorForTest();
      const RECT w0 = widget.rect();
      const RECT blk = widget.layout().icon;
      const POINT click{(blk.left + blk.right) / 2, (blk.top + blk.bottom) / 2};
      POINT cl{click.x, click.y};
      ScreenToClient(wh, &cl);
      const int moveDx = 30;
      SendMessageW(wh, WM_LBUTTONDOWN, MK_LBUTTON, lpFor(click, wh));
      const bool capOk = widget.captureHeldForTest() && GetCapture() == wh;
      const LPARAM moveLp = (LPARAM)(((unsigned short)(unsigned short)cl.y << 16) |
                                     (unsigned short)(cl.x + moveDx));
      SendMessageW(wh, WM_MOUSEMOVE, MK_LBUTTON, moveLp);
      const POINT a1 = widget.anchorForTest();
      Check(L"X-01 前置：收起态真实鼠标按下取得捕获", capOk,
            L"captureHeld=" + std::to_wstring(widget.captureHeldForTest() ? 1 : 0));
      Check(L"X-01 真实鼠标拖动位移基准 = 锚点（投影边距不引入跳动）",
            a1.x - a0.x == moveDx && a1.y - a0.y == 0,
            L"锚点 (" + std::to_wstring(a0.x) + L"," + std::to_wstring(a0.y) + L") → (" +
                std::to_wstring(a1.x) + L"," + std::to_wstring(a1.y) + L") 增量=(" +
                std::to_wstring(a1.x - a0.x) + L"," + std::to_wstring(a1.y - a0.y) +
                L") 期望=(" + std::to_wstring(moveDx) + L",0) 窗口=" + RectStr(w0));
      SendMessageW(wh, WM_LBUTTONUP, 0, moveLp);
      if (GetCapture() == wh) ReleaseCapture();
      widget.MoveTo(a0.x, a0.y);
      widget.SetShadowMarginDip(0);
      settleCollapsed();
    }

    // ---- X-02 ----
    {
      settleCollapsed();
      widget.SetShadowMarginDip(10);
      widget.RelayoutAndRedraw();
      const POINT a0 = widget.anchorForTest();
      const RECT w0 = widget.rect();
      RECT suggested{w0.left - 137, w0.top - 91, w0.left - 137 + (w0.right - w0.left),
                     w0.top - 91 + (w0.bottom - w0.top)};
      const UINT curDpi = mf::DpiForWindow(wh);
      SendMessageW(wh, WM_DPICHANGED, MAKEWPARAM(curDpi, curDpi), (LPARAM)&suggested);
      const POINT a1 = widget.anchorForTest();
      const RECT w1 = widget.rect();
      Check(L"X-02 WM_DPICHANGED 不把系统 suggested 外框当作锚点",
            a1.x == a0.x && a1.y == a0.y,
            L"锚点 (" + std::to_wstring(a0.x) + L"," + std::to_wstring(a0.y) + L") → (" +
                std::to_wstring(a1.x) + L"," + std::to_wstring(a1.y) + L") suggested=(" +
                std::to_wstring(suggested.left) + L"," + std::to_wstring(suggested.top) +
                L") 窗口 " + RectStr(w0) + L" → " + RectStr(w1));
      widget.MoveTo(a0.x, a0.y);
      widget.SetShadowMarginDip(0);
      settleCollapsed();
    }

    // ---- X-03 ----
    {
      settleCollapsed();
      widget.SetShadowMarginDip(10);
      widget.RelayoutAndRedraw();
      const RECT blk = widget.layout().icon;
      const POINT click{(blk.left + blk.right) / 2, (blk.top + blk.bottom) / 2};
      SendMessageW(wh, WM_LBUTTONDOWN, MK_LBUTTON, lpFor(click, wh));
      const bool held = (GetCapture() == wh) && widget.captureHeldForTest();
      const std::wstring heldDetail =
          L"captureHeld=" + std::to_wstring(held ? 1 : 0);
      SendMessageW(wh, WM_CANCELMODE, 0, 0);
      const bool released = (GetCapture() != wh) && !widget.captureHeldForTest();
      Check(L"X-03 前置：WM_CANCELMODE 前图标拖动持有捕获", held, heldDetail);
      Check(L"X-03 WM_CANCELMODE 取消拖动后释放捕获（captureHeld 归零）",
            released && !widget.dragging(),
            L"GetCapture==hwnd? " + std::to_wstring(GetCapture() == wh ? 1 : 0) +
                L" captureHeld=" + std::to_wstring(widget.captureHeldForTest() ? 1 : 0));
      if (GetCapture() == wh) ReleaseCapture();
      widget.SetShadowMarginDip(0);
      settleCollapsed();
    }
  }

  // ================= 负向自证 =================
  Row(L"\n## 负向自证");
  {
    const int savedBad = g_bad;
    const int savedChecks = g_checks;
    // 故意错：断言"一个空 RECT 的宽度是 123"
    RECT empty{};
    Check(L"[自证] 空矩形宽度应为 123（故意错）", (empty.right - empty.left) == 123, L"负向用例");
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
    const std::wstring path = outDir + L"\\widget-report.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      const std::string u8 = Narrow(g_table);
      DWORD wrote = 0;
      WriteFile(h, u8.data(), (DWORD)u8.size(), &wrote, nullptr);
      CloseHandle(h);
      Log::Info(L"test-widget 报告已写: " + path);
    }
  }

  Log::Info(L"test-widget 完成 checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(realBad));
  widget.Destroy();
  return (realBad == 0) ? 0 : 2;
}

}  // namespace mf
