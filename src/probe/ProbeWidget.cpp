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
#include "config/ConfigStore.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"

#include "shell/IconService.h"
#include "ui/DesktopGrid.h"
#include "ui/FolderWindow.h"

#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeWidgetDrag.h"
namespace mf {

int RunTestWidget(const std::wstring& outDir) {
  probe::Gate gate(L"widget");
  Log::Info(L"test-widget 开始，输出目录: " + outDir);
  gate.table += L"# B4 test-widget 判定表（真窗口 + LayoutEngine + Renderer，程序内驱动）\n";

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
    gate.Check(L"挂件窗口创建", false, L"Create 返回 false");
    gate.Row(std::wstring(L"结论: fail"));
    return 2;
  }
  gate.Check(L"挂件窗口创建", true, L"hwnd=" + std::to_wstring((uintptr_t)widget.hwnd()));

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
  const probe::WidgetSource srcs[] = {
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
  probe::WidgetCases suite{widget, gate, dir, dpi, kProbeGridPxX, kProbeGridPxY};
  suite.LayoutAndHitTest();
  suite.Animation();
  suite.KeyboardAndPaging();
  suite.DragAndSnap();
  suite.DirectionAndRelayout();
  suite.Snapshots();
  // ================= ⑦b 窗口生长 + Launchpad 式内容交叉淡变（2026-10-15） =================
  // 为什么单开一节：这是**新机制**（逐帧改真实窗口矩形 + 两趟复合渲染），
  //   与 ⑦ 的"内容缩放"是两条路。若不单独断言，把 AnimatedWidgetRect 换回终态矩形、
  //   或把交叉淡变的权重曲线写成常量时，既有断言**全绿** ——
  //   属 KI-088/KI-102/KI-105 同族（新增机制零覆盖 / 弱断言）。
  gate.Row(L"\n## 窗口生长 + Launchpad 式内容交叉淡变");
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
      gate.Check(L"生长尺寸：宽高 0→1 单调增大",
            w25 < w50 && w50 < w75 && w75 < (g1.right - g1.left) && h25 < h75,
            L"w(.25/.5/.75)=" + std::to_wstring(w25) + L"/" + std::to_wstring(w50) + L"/" +
                std::to_wstring(w75) + L" h(.25/.75)=" + std::to_wstring(h25) + L"/" +
                std::to_wstring(h75));
      gate.Check(L"生长端点：p=0 逐值等于起点矩形",
            g0.left == gFrom.left && g0.top == gFrom.top && g0.right == gFrom.right &&
                g0.bottom == gFrom.bottom, L"p=0 应逐值等于收起态包围盒");
      gate.Check(L"生长端点：p=1 逐值等于终点矩形",
            g1.left == gTo.left && g1.top == gTo.top && g1.right == gTo.right &&
                g1.bottom == gTo.bottom, L"p=1 应逐值等于展开包围盒");
      // 中心铺开的核心判据：p=0.5 的中心 == 两端中心的中点（容许 1px 取整）
      {
        const double wantCx = ((gFrom.left + gFrom.right) / 2.0 + (gTo.left + gTo.right) / 2.0) / 2.0;
        const double wantCy = ((gFrom.top + gFrom.bottom) / 2.0 + (gTo.top + gTo.bottom) / 2.0) / 2.0;
        const double gotCx = (r50.left + r50.right) / 2.0;
        const double gotCy = (r50.top + r50.bottom) / 2.0;
        gate.Check(L"中心铺开：p=0.5 的中心 = 两端中心的中点（±1px）",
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
        gate.Check(L"中心铺开：p=0.25 不存在被钉死的角（不是向一边打开）", !anyFixed,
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
      gate.Check(L"生长起点 == 收起态包围盒（接线已接上）",
            at0.left == blk.left && at0.top == blk.top && at0.right == blk.right &&
                at0.bottom == blk.bottom,
            L"p=0=(" + std::to_wstring(at0.left) + L"," + std::to_wstring(at0.top) + L"," +
                std::to_wstring(at0.right) + L"," + std::to_wstring(at0.bottom) + L") 收起态=(" +
                std::to_wstring(blk.left) + L"," + std::to_wstring(blk.top) + L"," +
                std::to_wstring(blk.right) + L"," + std::to_wstring(blk.bottom) + L")");
      const RECT wid = widget.layout().widget;
      gate.Check(L"生长终点 == 展开包围盒（接线已接上）",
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
      gate.Check(L"D59 亚像素端点：p=0 的浮点矩形逐值 == 收起端",
            ff0.left == (float)from.left && ff0.top == (float)from.top &&
                ff0.right == (float)from.right && ff0.bottom == (float)from.bottom,
            L"浮点=(" + std::to_wstring(ff0.left) + L"," + std::to_wstring(ff0.top) + L"," +
                std::to_wstring(ff0.right) + L"," + std::to_wstring(ff0.bottom) +
                L") 期望逐值等于收起端");
      gate.Check(L"D59 亚像素端点：p=1 的浮点矩形逐值 == 展开端",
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
      gate.Check(L"D59 中途内容几何是**小数**（400 帧里 >200 帧宽/高非整数；退回整数取整 ⇒ 恒 0 ⇒ 红）",
            subPixelFrames > 200,
            L"非整数帧=" + std::to_wstring(subPixelFrames) + L"/400，最大偏离整数=" +
                std::to_wstring(worstFrac) + L"px");
      gate.Check(L"D59 内容恒被整数窗口完整包含（向外取整），每边余量 <1px",
            contained && maxGap < 1.001,
            std::wstring(contained ? L"包含=是" : L"包含=**否**（内容会被窗口裁掉）") +
                L"，最大余量=" + std::to_wstring(maxGap) + L"px");
      gate.Check(L"D59 存在「窗口没变、内容动了 >0.1px」的相邻帧（台阶被消掉的直接证据；取整口径 ⇒ 0 ⇒ 红）",
            subPixelMoves >= 20,
            L"实测=" + std::to_wstring(subPixelMoves) +
                L" 对（399 对相邻帧中；窗口按 1px 台阶走，内容按小数走）");
    }

    const auto areas = suite.GrowthAndViewport();
    suite.MorphContinuity(areas);
    suite.MorphEndpoints();
  }

  suite.TextAndCollapse(srcs);
  suite.InteractionAndFeedback();
  probe::RunDragRegression(widget, gate);
  // ================= 负向自证 =================
  gate.Row(L"\n## 负向自证");
  {
    const int savedBad = gate.bad;
    const int savedChecks = gate.checks;
    // 故意错：断言"一个空 RECT 的宽度是 123"
    RECT empty{};
    gate.Check(L"[自证] 空矩形宽度应为 123（故意错）", (empty.right - empty.left) == 123, L"负向用例");
    const bool caught = (gate.bad == savedBad + 1);
    gate.bad = savedBad;
    gate.checks = savedChecks;
    gate.Check(L"负向自证：错误期望值确实被判红", caught, caught ? L"已报红" : L"未报红（夹具不可信！）");
  }

  const int realBad = gate.bad;
  gate.Row(L"\n## 汇总");
  gate.Row(L"checks=" + std::to_wstring(gate.checks) + L" fail=" + std::to_wstring(realBad));
  gate.Row(std::wstring(L"结论: ") + (realBad == 0 ? L"pass" : L"fail"));

  if (!outDir.empty()) {
    const std::wstring path = outDir + L"\\widget-report.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      const std::string u8 = Narrow(gate.table);
      DWORD wrote = 0;
      WriteFile(h, u8.data(), (DWORD)u8.size(), &wrote, nullptr);
      CloseHandle(h);
      Log::Info(L"test-widget 报告已写: " + path);
    }
  }

  Log::Info(L"test-widget 完成 checks=" + std::to_wstring(gate.checks) + L" fail=" +
            std::to_wstring(realBad));
  widget.Destroy();
  return (realBad == 0) ? 0 : 2;
}

}  // namespace mf
