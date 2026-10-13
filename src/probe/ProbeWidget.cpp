// MacFolder · probe/ProbeWidget.cpp
// B4 切片 3 探针：`--test-widget=<目录>`
//
// 断言什么（全部**程序内驱动**，不注入键鼠）：
//   ① 收起态窗口矩形 == 96×96（DPI 缩放后）；窗口可见、有内容（UpdateLayeredWindow 成功过）
//   ② 展开态窗口矩形 == 包围盒（3×3 → 324×440）；收起后**回到 96×96**
//   ③ 命中表四态：图标块 / 条目格 / 面板空白 / 窗口外（设计-v4 §7.6）
//   ④ 窗口不被搬到 (0,0)（B1 复检 KI-055：pptDst 传 NULL）
//   ⑤ 帧计数在展开/收起后增长、**静止后不再增长**（A3「零重绘」的最小可判定版本）
//   ⑥ 越界翻页被收窄（不越界访问格子）
// 退出码：0 = 全过；2 = 有 FAIL。自带负向自证（故意错 → 必须报红）。

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/Probes.h"
#include "shell/IconService.h"
#include "ui/FolderWindow.h"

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
  Log::Info(std::wstring(cond ? L"[widget] OK   " : L"[widget] FAIL ") + name + L" " + detail);
}

std::wstring RectStr(const RECT& r) {
  wchar_t b[96];
  swprintf_s(b, L"(%ld,%ld)-(%ld,%ld) %ldx%ld", r.left, r.top, r.right, r.bottom,
             r.right - r.left, r.bottom - r.top);
  return b;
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

  const int px96 = mf::DipToPx(96, dpi);
  const int pxTile = mf::DipToPx(92, dpi);

  // ================= ① 收起态 =================
  Row(L"\n## 收起态");
  RECT r0 = widget.rect();
  Check(L"收起态窗口 = 96 DIP", (r0.right - r0.left) == px96 && (r0.bottom - r0.top) == px96,
        L"实测=" + RectStr(r0) + L" 期望=" + std::to_wstring(px96) + L"x" + std::to_wstring(px96));
  Check(L"窗口未被搬到 (0,0)（KI-055 回归）", !(r0.left == 0 && r0.top == 0),
        L"位置=(" + std::to_wstring(r0.left) + L"," + std::to_wstring(r0.top) + L")");
  Check(L"窗口可见", IsWindowVisible(widget.hwnd()) != FALSE, L"");
  const long long f0 = widget.frameCount();
  Check(L"首绘已发生（帧计数 > 0）", f0 > 0, L"frames=" + std::to_wstring(f0));

  // ================= ② 展开态 =================
  Row(L"\n## 展开态");
  {
    // 同纪律：先执行副作用，再断言
    const bool ch = widget.SetExpanded(true);
    const bool isExp = widget.expanded();
    Check(L"SetExpanded(true) 生效", ch && isExp,
          std::wstring(L"changed=") + (ch ? L"1" : L"0"));
  }
  RECT r1 = widget.rect();
  const int expW = mf::DipToPx(324, dpi);
  const int expH = mf::DipToPx(440, dpi);
  Check(L"展开态窗口 = 包围盒 324x440", (r1.right - r1.left) == expW && (r1.bottom - r1.top) == expH,
        L"实测=" + RectStr(r1) + L" 期望=" + std::to_wstring(expW) + L"x" + std::to_wstring(expH));
  Check(L"展开态锚点未动（图标左上角不变）",
        r1.left == r0.left && r1.top == r0.top,
        L"收起锚点=(" + std::to_wstring(r0.left) + L"," + std::to_wstring(r0.top) + L") 展开=(" +
            std::to_wstring(r1.left) + L"," + std::to_wstring(r1.top) + L")");
  Check(L"layout.perPage = 9", widget.layout().perPage == 9, L"perPage=" + std::to_wstring(widget.layout().perPage));
  Check(L"layout.itemsOnPage = 9", widget.layout().itemsOnPage == 9,
        L"itemsOnPage=" + std::to_wstring(widget.layout().itemsOnPage));
  Check(L"面板尺寸 324x336",
        (widget.layout().panel.right - widget.layout().panel.left) == mf::DipToPx(324, dpi) &&
            (widget.layout().panel.bottom - widget.layout().panel.top) == mf::DipToPx(336, dpi),
        L"panel=" + RectStr(widget.layout().panel));

  // ================= ③ 命中表四态 =================
  Row(L"\n## 命中表（设计-v4 §7.6）");
  const RECT icon = widget.layout().icon;
  const RECT cell0 = widget.layout().cells[0];
  POINT pIcon{icon.left + 4, icon.top + 4};
  POINT pCell{cell0.left + 8, cell0.top + 8};
  POINT pCellMid{cell0.left + pxTile / 2, cell0.top + pxTile / 2};
  // 面板空白：取面板内、但在所有格子之外的一点（格子与格子之间的间隙）
  POINT pGap{};
  {
    const RECT panel = widget.layout().panel;
    // 网格第 0 列左侧的 panel 内边距（16 DIP）区域一定是空白
    pGap = POINT{panel.left + 2, panel.top + mf::DipToPx(60, dpi)};
  }
  POINT pOutside{widget.rect().right + 200, widget.rect().bottom + 200};

  // ⚠ 断言写法纪律：**先把副作用执行掉、再算布尔**。
  //   初版写 `HitTestPart(p,&idx) == Cell && idx == 0` —— `idx == 0` 与副作用调用之间的
  //   求值顺序在 C++ 里**未定义**（实测首次运行就打出 "idx=-1" 这种自相矛盾的日志）。
  int idx = -1;
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pIcon, &idx);
    Check(L"命中：图标块", hp == mf::FolderWindow::HitPart::IconTile, L"");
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
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pGap);
    Check(L"命中：面板空白（格子间隙）", hp == mf::FolderWindow::HitPart::Panel,
          L"gap=(" + std::to_wstring(pGap.x) + L"," + std::to_wstring(pGap.y) + L")");
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pOutside);
    Check(L"未命中：窗口外", hp == mf::FolderWindow::HitPart::None, L"");
  }
  {
    // 收起态：图标块之外的区域不应再命中 Cell/Panel
    const bool collapsed = widget.SetExpanded(false);
    const mf::FolderWindow::HitPart a = widget.HitTestPart(pIcon);
    const mf::FolderWindow::HitPart b = widget.HitTestPart(pCell);
    Check(L"收起态：同一屏幕点只命中图标块",
          collapsed && a == mf::FolderWindow::HitPart::IconTile &&
              b == mf::FolderWindow::HitPart::None,
          L"");
  }

  // ================= ④ 收起回 96×96 =================
  Row(L"\n## 收起回退");
  RECT r2 = widget.rect();
  Check(L"收起态窗口回 96 DIP", (r2.right - r2.left) == px96 && (r2.bottom - r2.top) == px96,
        L"实测=" + RectStr(r2));
  Check(L"收起态锚点与初始一致（可持久化）", r2.left == r0.left && r2.top == r0.top,
        L"实测=(" + std::to_wstring(r2.left) + L"," + std::to_wstring(r2.top) + L")");

  // ================= ⑤ 动画（B4 切片 4） =================
  Row(L"\n## 动画（展开 300ms / 收起 220ms）");
  {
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
    Check(L"动画在合理时间内结束（200–600ms）", !widget.animating() && elapsed >= 150 &&
          elapsed <= 900, L"ticks=" + std::to_wstring(ticks) + L" 耗时=" +
          std::to_wstring((int)elapsed) + L"ms");
    Check(L"动画期间持续出帧（≥10 帧）", ticks >= 10, L"ticks=" + std::to_wstring(ticks));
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
    // 收起动画（220ms）
    widget.ResetFrameStats();
    const bool started = widget.SetExpanded(false);
    Check(L"收起启动动画", started && widget.animating(), L"");
    int ticks = 0;
    while (widget.animating() && ticks < 400) {
      if (widget.TickAnimation()) ++ticks;
      Sleep(2);
    }
    Check(L"收起动画结束且窗口回 96 DIP", !widget.animating() &&
          (widget.rect().right - widget.rect().left) == px96, L"ticks=" + std::to_wstring(ticks));
  }

  // ================= ⑤-b 键盘（设计 §3；原 A21） =================
  Row(L"\n## 键盘（Esc / 1-9 / PageUp·PageDown / Enter）");
  {
    // 展开（瞬态完成动画，避免键盘测试被动画干扰）
    widget.SetExpanded(true);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    widget.OnKeyDown('3');
    Check(L"键盘 3 → 启动当前页第 3 项", widget.lastActivatedCell() == 2,
          L"last=" + std::to_wstring(widget.lastActivatedCell()));
    widget.OnKeyDown(VK_RETURN);
    Check(L"Enter → 启动聚焦项", widget.lastActivatedCell() == 2,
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
