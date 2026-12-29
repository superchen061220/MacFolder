#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include "common/Dpi.h"
#include <cmath>

namespace mf::probe {
void WidgetCases::InteractionAndFeedback() {
  // ================= ⑧ KI-232/233/234 鼠标交互响应（2026-10-27 用户上报「鼠标交互不灵敏」） =================
  //   三条都是**鼠标上根本没有这条路**的契约缺口（设计-v6 §3/§5 有明文，产品只实现了键盘那一半），
  //   全部用**真实消息路径**验证（PostMessage 到本窗口 + 就地泵；不注入系统级输入，附录 C 第 1 条）。
  //   ⚠ 不放在前面几段里，是因为它们要改"网格/条目数"，会影响后面定序截图的尺寸判据。
  gate.Row(L"\n## 鼠标交互响应（单击启动 / 滚轮翻页 / 标签命中）");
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
      gate.Check(L"KI-232 单击条目 → 启动（落点就是被点的那一项）",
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
      gate.Check(L"KI-233 滚轮向下 → 下一页（修前无 WM_MOUSEWHEEL 分支）",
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
      gate.Check(L"KI-234 收起态点标签（块下方）→ 命中图标块（修前是死区）",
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
  gate.Row(L"\n## ⑨ KI-231①：生长动画期点击条目（排队到落定）");
  {
    const bool q = mf::FolderWindow::ShouldQueueClickDuringGrow(
        /*expanded=*/true, /*running=*/true, mf::AnimKind::Expand, /*progress=*/0.80);
    gate.Check(L"KI-231① 策略：展开中 80% ⇒ 排队", q, L"got=" + std::to_wstring((int)q));
    const bool qEarly = mf::FolderWindow::ShouldQueueClickDuringGrow(true, true,
                                                                    mf::AnimKind::Expand, 0.20);
    gate.Check(L"KI-231① 策略：展开中 20%（格位还没对齐）⇒ 不排队", !qEarly,
          L"got=" + std::to_wstring((int)qEarly));
    const bool qCollapse = mf::FolderWindow::ShouldQueueClickDuringGrow(true, true,
                                                                       mf::AnimKind::Collapse, 0.80);
    gate.Check(L"KI-231① 策略：收起动画期 ⇒ 不排队", !qCollapse, L"got=" + std::to_wstring((int)qCollapse));
    const bool qIdle = mf::FolderWindow::ShouldQueueClickDuringGrow(true, false,
                                                                   mf::AnimKind::Expand, 1.0);
    gate.Check(L"KI-231① 策略：静止态 ⇒ 不排队（走普通单击路径）", !qIdle,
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
    gate.Check(L"KI-231① 生长动画期点第 4 格 → 落定后启动第 4 项（修前：什么都不发生）",
          widget.lastLaunchedItemIndex() == cell,
          L"lastLaunched=" + std::to_wstring(widget.lastLaunchedItemIndex()) + L" 期望=" +
              std::to_wstring(cell) + L" 动画中=" + std::to_wstring((int)stillAnimating) +
              L" 排队兑现=" + std::to_wstring(widget.growClickFlushes()) + L"次 修前值=" +
              std::to_wstring(beforeIdx));

    // B13-06：生长动画期按住跨越终帧不得提前启动；异格松手取消；同格松手仅启动一次
    {
      const RECT cr0 = widget.layout().cells[0];
      const POINT pc0{cr0.left + (cr0.right - cr0.left) / 2, cr0.top + (cr0.bottom - cr0.top) / 2};

      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const int flush0 = widget.growClickFlushes();
      widget.SetExpanded(true);
      Sleep(230);
      widget.TickAnimation();
      const bool animAtPress1 = widget.animating();
      SendMessageW(h2, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor2(pc, h2));
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const int flushAfterFinish1 = widget.growClickFlushes();
      gate.Check(L"B13-06 生长动画期长按跨越终帧未松手时不提前启动",
                 animAtPress1 && flushAfterFinish1 == flush0,
                 L"animAtPress=" + std::to_wstring((int)animAtPress1) +
                     L" flushes=" + std::to_wstring(flushAfterFinish1) + L"/" +
                     std::to_wstring(flush0));
      SendMessageW(h2, WM_LBUTTONUP, 0, lParamFor2(pc0, h2));
      gate.Check(L"B13-06 跨越终帧后移到异格松手取消启动",
                 widget.growClickFlushes() == flush0,
                 L"flushes=" + std::to_wstring(widget.growClickFlushes()) + L"/" +
                     std::to_wstring(flush0));

      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const int flush1 = widget.growClickFlushes();
      widget.SetExpanded(true);
      Sleep(230);
      widget.TickAnimation();
      const bool animAtPress2 = widget.animating();
      SendMessageW(h2, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor2(pc, h2));
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      const bool heldQuiet = widget.growClickFlushes() == flush1;
      SendMessageW(h2, WM_LBUTTONUP, 0, lParamFor2(pc, h2));
      gate.Check(L"B13-06 跨越终帧后同格松手仅启动一次",
                 animAtPress2 && heldQuiet && widget.growClickFlushes() == flush1 + 1 &&
                     widget.lastLaunchedItemIndex() == cell,
                 L"animAtPress=" + std::to_wstring((int)animAtPress2) +
                     L" flushes=" + std::to_wstring(widget.growClickFlushes()) + L"/" +
                     std::to_wstring(flush1 + 1));

      // 跨越终帧后若发生翻页，即使松手落在同格坐标也不得误启动下一页条目
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.SetPage(0);
      const int flush2 = widget.growClickFlushes();
      widget.SetExpanded(true);
      Sleep(230);
      widget.TickAnimation();
      const bool animAtPress3 = widget.animating();
      SendMessageW(h2, WM_LBUTTONDOWN, MK_LBUTTON, lParamFor2(pc0, h2));
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      widget.SetPage(1);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      SendMessageW(h2, WM_LBUTTONUP, 0, lParamFor2(pc0, h2));
      gate.Check(L"B13-06 跨越终帧后翻页再同格松手取消启动",
                 animAtPress3 && widget.page() == 1 && widget.growClickFlushes() == flush2,
                 L"page=" + std::to_wstring(widget.page()) + L" flushes=" +
                     std::to_wstring(widget.growClickFlushes()) + L"/" +
                     std::to_wstring(flush2));
      widget.SetPage(0);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }
  }

  // ================= B7b-3b/3c（2026-10-28）：气泡（tooltip / 反馈）=================
  //   覆盖什么：① 策略纯函数（四条组合）② 落位纯函数（下方/翻上/夹回）③ **接线**：
  //   悬停 → 600ms → 兑现；启动成功/失败/失效三种反馈文案。
  //   不覆盖什么：气泡**上屏观感**（ULW 窗口在探针里从不 ShowWindow）—— 逐像素正确性由
  //   `--test-render` 的 12 条断言守，观感属人工验收项。
  gate.Row(L"\n## B7b-3b/3c 气泡接线");
  {
    // ① 策略：三条同时成立才弹
    gate.Check(L"气泡策略：展开+静止+已截断 ⇒ 弹",
          mf::FolderWindow::ShouldShowNameTip(true, false, true), L"");
    gate.Check(L"气泡策略：名字没被截断 ⇒ 不弹",
          !mf::FolderWindow::ShouldShowNameTip(true, false, false), L"");
    gate.Check(L"气泡策略：动画中 ⇒ 不弹",
          !mf::FolderWindow::ShouldShowNameTip(true, true, true), L"");
    gate.Check(L"气泡策略：收起态 ⇒ 不弹",
          !mf::FolderWindow::ShouldShowNameTip(false, false, true), L"");

    // ② 落位（纯函数：不建窗口）
    const RECT wa{0, 0, 1920, 1040};
    const RECT anchor{100, 100, 195, 195};   // 95×95 的格子
    const RECT below = mf::BubbleWindow::PlaceFor(anchor, 200, 29, wa, 6);
    const int expLeft = anchor.left + (95 - 200) / 2;
    gate.Check(L"气泡落位：锚点下方居中（与格子留 6px 缝）",
          below.top == anchor.bottom + 6 && std::abs(below.left - expLeft) <= 1 &&
              below.bottom - below.top == 29,
          L"l=" + std::to_wstring(below.left) + L" t=" + std::to_wstring(below.top) + L" 期望l=" +
              std::to_wstring(expLeft) + L" t=" + std::to_wstring(anchor.bottom + 6));
    const RECT anchorLow{800, 1000, 895, 1035};   // 贴工作区底：下方放不下
    const RECT above = mf::BubbleWindow::PlaceFor(anchorLow, 200, 29, wa, 6);
    gate.Check(L"气泡落位：下方放不下 ⇒ 翻到上方",
          above.bottom == anchorLow.top - 6 && above.top >= wa.top,
          L"t=" + std::to_wstring(above.top) + L" b=" + std::to_wstring(above.bottom));
    const RECT anchorRight{1880, 100, 1915, 195};   // 贴右边界
    const RECT clamped = mf::BubbleWindow::PlaceFor(anchorRight, 300, 29, wa, 6);
    gate.Check(L"气泡落位：贴右边界 ⇒ 夹回工作区", clamped.right == wa.right,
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
    gate.Check(L"气泡接线：悬停在被截断的条目上 ⇒ 起待弹提示", tipLong == 0,
          L"tipCell=" + std::to_wstring(tipLong));
    gate.Check(L"气泡接线：悬停在完整名字上 ⇒ 不起提示（且上一格的已撤）", tipShort == -1,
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
    gate.Check(L"气泡接线：定时器到点 ⇒ 兑现一次（文案 = 完整名字）且状态被消费",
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
    gate.Check(L"反馈接线：失效条目 ⇒「目标已不在」", fbMissing.find(L"目标已不在") != std::wstring::npos,
          fbMissing);
    gate.Check(L"反馈接线：启动失败 ⇒「启动失败」", fbFail.find(L"启动失败") != std::wstring::npos, fbFail);
    gate.Check(L"反馈接线：启动成功 ⇒「已启动」", fbOk.find(L"已启动") != std::wstring::npos, fbOk);
  }

  // ================= B7b-4a（2026-10-28）：外投影（窗口留边距）=================
  //   只验**接线**：窗口真的变大了一圈、静止帧画布也跟着变大（否则 ULW 会把窗口缩回去）、
  //   那圈 margin 在命中测试里被当成"面板外部"（设计取舍，不是 bug）。
  //   投影的**像素**（画没画上、有没有压到玻璃）由 `--test-render` 的 5 条断言守。
  gate.Row(L"\n## B7b-4a 外投影接线");
  {
    const RECT bbox = widget.layout().widget;          // 内容包围盒（屏幕坐标）
    widget.SetShadowMarginDip(12);
    const int m = widget.ShadowMarginPx();             // DipToPx(12, dpi)
    const RECT wr = widget.rect();
    gate.Check(L"外投影：窗口 = 内容包围盒 + 2×margin",
          m > 0 && (wr.right - wr.left) == (bbox.right - bbox.left) + 2 * m &&
              (wr.bottom - wr.top) == (bbox.bottom - bbox.top) + 2 * m,
          L"win=" + RectStr(wr) + L" bbox=" + RectStr(bbox) + L" m=" + std::to_wstring(m));

    // 静止帧画布必须同步外扩：ULW 按位图尺寸设窗口，漏了这一条窗口会在静止时被缩回去
    RenderSurface st;
    if (widget.RenderToSurface(1.0, &st)) {
      gate.Check(L"外投影：静止帧画布 = 窗口矩形（ULW 不会把窗口缩回去）",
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
      gate.Check(L"外投影：静止帧顶边环带里有投影像素", dark > 100, L"dark=" + std::to_wstring(dark));
    } else {
      gate.Check(L"外投影：静止帧渲染成功", false, L"RenderToSurface 返回 false");
    }

    // 命中：margin 环带里既不是面板、也不是图标块（⇒ 展开态点它 = 点"外面"）
    const POINT ring{widget.rect().left + 2, (bbox.top + bbox.bottom) / 2};
    const FolderWindow::HitPart hp = widget.HitTestPart(ring);
    gate.Check(L"外投影：环带内点击不算面板内部（设计取舍：那圈会吃鼠标）",
          hp == FolderWindow::HitPart::None,
          L"hit=" + std::to_wstring((int)hp));

    widget.SetShadowMarginDip(0);
    const RECT back = widget.rect();
    gate.Check(L"外投影：关掉后窗口回到内容包围盒（margin=0 逐值不变）",
          (back.right - back.left) == (bbox.right - bbox.left) &&
              (back.bottom - back.top) == (bbox.bottom - bbox.top),
          L"win=" + RectStr(back));
  }
}
}  // namespace mf::probe
