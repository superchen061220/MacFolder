#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include "common/Dpi.h"
#include <cmath>

namespace mf::probe {
void WidgetCases::DirectionAndRelayout() {
  // ================= ⑥-c 展开方向自动翻转（用户试用当场发现"不翻转"） =================
  gate.Row(L"\n## 展开方向自动翻转（设计-v4 §3 规则③ / D1）");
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
      gate.Check(L"居中放大（真窗口）：面板中心 ≈ 块中心（X，±1px）", std::abs(pcx - bcx) <= 1.0,
            L"块中心x=" + std::to_wstring((int)bcx) + L" 面板中心x=" + std::to_wstring((int)pcx));
      gate.Check(L"居中放大（真窗口）：面板中心 ≈ 块中心（Y，±1px）", std::abs(pcy - bcy) <= 1.0,
            L"块中心y=" + std::to_wstring((int)bcy) + L" 面板中心y=" + std::to_wstring((int)pcy));
      gate.Check(L"居中放大（真窗口）：面板完整可见", lay.fullyVisible, L"panel=" + RectStr(lay.panel));
      // 展开态窗口必须 == 展开包围盒（渲染原点一致）
      const RECT wr = widget.rect();
      gate.Check(L"居中放大（真窗口）：窗口 == 展开包围盒",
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
      gate.Check(L"贴左下角展开：面板完整可见（居中退化后 clamp 生效）", lay.fullyVisible,
            L"panel=" + RectStr(lay.panel) + L" work=" + RectStr(wa));
      const bool anyClamp = lay.clampedL || lay.clampedT || lay.clampedR || lay.clampedB;
      gate.Check(L"贴左下角展开：确实触发了 clamp", anyClamp,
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
      gate.Check(L"拖出右下边界被夹住（锚点完整可见）",
            a.x >= workNow.left && a.y >= workNow.top &&
                a.x + iconQ <= workNow.right && a.y + iconQ <= workNow.bottom,
            L"anchor=(" + std::to_wstring(a.x) + L"," + std::to_wstring(a.y) + L")+" +
                std::to_wstring(iconQ) + L" work=" + RectStr(workNow));
      // 精确到像素：锚点右上限 = 工作区右缘 - 格口边长
      gate.Check(L"右下夹取精确贴边（锚点右/下缘 == 工作区右/下缘）",
            a.x + iconQ == workNow.right && a.y + iconQ == workNow.bottom,
            L"anchor.right=" + std::to_wstring(a.x + iconQ) + L" work.right=" +
                std::to_wstring(workNow.right) + L" anchor.bottom=" +
                std::to_wstring(a.y + iconQ) + L" work.bottom=" +
                std::to_wstring(workNow.bottom));
      // 朝"左上方远远超出"拖
      widget.DragBy(POINT{-9999, -9999});
      const POINT aLT = widget.anchorForTest();
      gate.Check(L"拖出左上边界被夹住（锚点）",
            aLT.x >= workNow.left && aLT.y >= workNow.top,
            L"anchor=(" + std::to_wstring(aLT.x) + L"," + std::to_wstring(aLT.y) + L")");
      // 夹住之后展开：面板必须完整可见（这是"边界概念"的最终目的）
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const auto& lay = widget.layout();
      gate.Check(L"贴左上角展开后面板完整可见",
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
  gate.Row(L"\n## 复检：状态变更重排 + 面板外点击收起");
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
      gate.Check(L"SetItems({}) 立即重排：layout 进入空态", lEmpty.empty,
            std::wstring(L"empty=") + (lEmpty.empty ? L"1" : L"0"));
      gate.Check(L"SetItems({}) 立即重排：窗口尺寸 == 空态包围盒",
            (rEmpty.right - rEmpty.left) == (lEmpty.widget.right - lEmpty.widget.left) &&
                (rEmpty.bottom - rEmpty.top) == (lEmpty.widget.bottom - lEmpty.widget.top),
            L"win=" + RectStr(rEmpty) + L" widget=" + RectStr(lEmpty.widget));
      // 再喂回 21 项 @5×4（2 页）→ 必须重排到 5×4 包围盒
      std::vector<mf::FolderWindow::Item> many;
      {
        for (int i = 0; i < 21; ++i) {
          mf::FolderWindow::Item it;
          it.name = L"条目 " + std::to_wstring(i);
          it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
          many.push_back(it);
        }
        widget.SetGrid(mf::GridSpec{5, 4});
        widget.SetItems(many);
      }
      const RECT r21 = widget.rect();
      const auto& l21 = widget.layout();
      gate.Check(L"SetItems(21) 立即重排：非空态且 pageCount=2", !l21.empty && l21.pageCount == 2,
            L"empty=" + std::to_wstring(l21.empty ? 1 : 0) + L" pageCount=" +
                std::to_wstring(l21.pageCount));
      gate.Check(L"SetItems(21) 立即重排：窗口尺寸 == 新包围盒（且比空态大）",
            (r21.right - r21.left) == (l21.widget.right - l21.widget.left) &&
                (r21.right - r21.left) > (rEmpty.right - rEmpty.left),
            L"空态宽=" + std::to_wstring(rEmpty.right - rEmpty.left) + L" 21项宽=" +
                std::to_wstring(r21.right - r21.left));
      widget.SetPage(1);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const RECT lastPage = widget.rect();
      gate.Check(L"REV-22 末页单项时窗口不缩小",
                 widget.layout().page == 1 && widget.layout().itemsOnPage == 1 &&
                 EqualRect(&r21, &lastPage), RectStr(lastPage));
      widget.SetItems(std::vector<mf::FolderWindow::Item>(many.begin(), many.begin() + 9));
      const auto& compact = widget.layout();
      const RECT r9 = widget.rect();
      gate.Check(L"REV-22 21 项减至 9 项自动回首页，宽度不变并收掉两行",
                 compact.page == 0 && compact.pageCount == 1 && compact.perPage == 20 &&
                 compact.gridUsed.rows == 2 && compact.cellCount == 9 && !compact.dotsVisible &&
                 r9.right - r9.left == r21.right - r21.left &&
                 (r21.bottom - r21.top) - (r9.bottom - r9.top) == 2 * pxStepSq,
                 L"原窗口=" + RectStr(r21) + L" 收行后=" + RectStr(r9));
      widget.SetItems(std::move(many));
    }

    // ---- 缺陷 B：`SetGrid` 不重排 ⇒ 网格切换后窗口尺寸/命中表还是旧的 ----
    {
      widget.SetGrid(mf::GridSpec{3, 3});
      const RECT r33 = widget.rect();
      const auto& l33 = widget.layout();
      gate.Check(L"SetGrid(3x3) 立即重排：窗口尺寸 == 3×3 包围盒",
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
      gate.Check(L"SetGrid(3x3) 立即重排：面板 = 2×留白 + 3×格边长（D32 方形）",
            (l33.panel.right - l33.panel.left) == expW33 &&
                (l33.panel.bottom - l33.panel.top) == expH33,
            L"panel=" + RectStr(l33.panel) + L" 期望=" + std::to_wstring(expW33) + L"x" +
                std::to_wstring(expH33));
      // 切到 4×4 必须真的变大（证明不是"没变所以没重排"这种假绿）
      widget.SetGrid(mf::GridSpec{4, 4});
      const RECT r44 = widget.rect();
      gate.Check(L"SetGrid(4x4) 立即重排：窗口变宽",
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
      gate.Check(L"展开后交互前置条件成立（真激活 或 持有捕获）",
            reallyActive || holdsCapture,
            std::wstring(L"真激活=") + (reallyActive ? L"1" : L"0") + L" 持有捕获=" +
                (holdsCapture ? L"1" : L"0") + L"（两者皆 0 ⇒ 面板外点击在真机上不可能生效）");

      // 抓取当前真实状态，供报告留档（人工可复核）
      gate.Row(L"     实测：hwnd=" + std::to_wstring((uintptr_t)h) + L" fg=" +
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
      gate.Check(L"面板外点击收起：WM_KILLFOCUS **不**收起（失去焦点不是「点了窗外」的证据）",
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
      gate.Check(L"面板外点击收起：WM_ACTIVATE(WA_INACTIVE) **不**收起（修 P0：展开后被系统回滚误判）",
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
      gate.Check(L"兜底模式：确实持有鼠标捕获", hadCapture,
            std::wstring(L"GetCapture()==hwnd? ") + (hadCapture ? L"是" : L"否"));

      // 菜单夹具模拟系统接管捕获并取消，不向桌面发送真实输入。
      for (auto kind : {FolderWindow::MenuKind::Panel, FolderWindow::MenuKind::Item}) {
        const RECT panel = widget.layout().panel;
        POINT pt{};
        bool found = false;
        for (int y = panel.top + 2; y < panel.bottom && !found; y += 3) {
          for (int x = panel.left + 2; x < panel.right; x += 3) {
            pt = {x, y};
            if (widget.MenuKindForPoint(pt) == kind) { found = true; break; }
          }
        }
        const bool item = kind == FolderWindow::MenuKind::Item;
        if (found && ScreenToClient(h, &pt)) {
          if (item) widget.InjectMenuChoiceForTest(FolderWindow::kMenuNone);
          else widget.InjectPanelMenuChoiceForTest(FolderWindow::kPanelMenuNone);
          SendMessageW(h, WM_RBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
        } else {
          found = false;
        }
        gate.Check(item ? L"展开态图标右键取消后仍展开且恢复捕获"
                        : L"展开态玻璃空白右键取消后仍展开且恢复捕获",
                   found && widget.expanded() && GetCapture() == h, L"");
      }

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
      gate.Check(L"面板外点击收起：捕获转移 → 收起（SetCapture 路径，不依赖激活）",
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
        gate.Check(L"面板外点击收起：捕获期内收到**窗外一击** → 收起（回归守卫）",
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
          gate.Check(L"KI-187 ①：面板中心一击 **不**收起（内部）", widget.expanded(),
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
          gate.Check(L"KI-187 ②：展开态点**原图标位置**（已被面板覆盖）→ **不**收起",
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
          gate.Check(L"KI-187 ③：面板四角内侧（圆角外的像素）也算内部 → 不收起",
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
          gate.Check(L"KI-187 ④：面板**外部**一击 → 收起",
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
      gate.Check(L"面板外点击收起：收起态失活为无操作（幂等）", !widget.expanded(), L"expanded=0");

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
      gate.Check(L"面板外点击收起：激活/获得焦点不收起（负向）",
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
}
}  // namespace mf::probe
