#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include "common/Dpi.h"
#include <cmath>
#include "shell/ProcessWatcher.h"
#include "ui/DesktopGrid.h"

namespace mf::probe {
void WidgetCases::LayoutAndHitTest() {
  // KI-105：探针格口 = 76 DIP(95px)，与真机同口径；D32 起**分轴**（收起居中用的是 X 轴格步，
  //   因为吸附格口 = min(stepX, stepY)，见 DesktopGrid::QueryWidgetIconSizePx）。
  const int pxStepX = gridX;   // 桌面格步（px，横向）——**D33 起只用于吸附，不再决定面板格距**
  const int pxStepY = gridY;   // 桌面格步（px，纵向）
  // D33：面板格边长 = 排版常量 kTileStepDip 落屏值（**不再与桌面网格对齐**，用户 2026-10-16 定稿）
  const int pxTile = mf::DipToPx(92, dpi);
  // ---- B4k：探针期望值（注入口径：格口 96 DIP / 块 48 DIP / 标签默认带）----
  int blockPxQ = 0; bool blockFromReg = false;
  widget.BlockSizeForTest(&blockPxQ, &blockFromReg);
  // ⚠ D56（KI-176 清零 warning）：原有两个"宽度/高度期望值"局部量（pxLabelW / pxLabelH）
  //   从未被引用（C4189）⇒ 已删除。标签几何的期望值现在只走下面的 ScaleDip 口径那一份，
  //   避免"两处口径各算一遍"（KI-105 同族）。
  const int pxLabelGap = mf::DipToPx(mf::LayoutEngine::kLabelGapDip, dpi);

  // ================= ① 收起态 =================
  gate.Row(L"\n## 收起态");
  // ---- B7b-1（2026-10-24）：主题三档接线 ----
  //   只验**产品侧接线**（SetThemeMode → contentDark），像素侧由 `--test-render` 守着。
  //   为什么这条必须在这里：`settings.theme` 从 B6b 起是"写而不读"，
  //   本轮若只改渲染器而漏了 main/窗口这一跳，面板上滑块会动、画面不变（KI-204 同族的"最后一跳")。
  {
    widget.SetThemeMode(L"light");
    const bool lightOk = !widget.contentDark();
    widget.SetThemeMode(L"dark");
    const bool darkOk = widget.contentDark();
    gate.Check(L"B7b-1 SetThemeMode(light) ⇒ 内容用深字", lightOk, L"contentDark=1（应为 0）");
    gate.Check(L"B7b-1 SetThemeMode(dark) ⇒ 内容用白字", darkOk, L"contentDark=0（应为 1）");
    // auto：结果取决于本机系统设置，**不断言方向**（那会让门禁随机器变），只断言"能解析且稳定"
    widget.SetThemeMode(L"auto");
    const bool auto1 = widget.contentDark();
    widget.SetThemeMode(L"auto");
    gate.Check(L"B7b-1 SetThemeMode(auto) 稳定可解析（同一机器两次一致）", auto1 == widget.contentDark(),
          auto1 ? L"本机解析为深色档" : L"本机解析为浅色档");
    widget.SetThemeMode(L"dark");  // 复原产品默认，避免影响后续段落的像素对照
  }
  RECT r0 = widget.rect();
  gate.Check(L"D39 收起态包围盒 = 正方形（边长 = 格口 S）",
        (r0.right - r0.left) == expColW && (r0.bottom - r0.top) == expColH,
        L"实测=" + RectStr(r0) + L" 期望=" + std::to_wstring(expColW) + L"x" +
            std::to_wstring(expColH) + L"（S=" + std::to_wstring(gridX) +
            L"；D39 前是 块∪标签 的 120x85，非方形导致等比插值到不了端点）");
  gate.Check(L"块尺寸 = 注入的图形规格（48 DIP）", blockPxQ == pxBlock && blockFromReg,
        L"blockPx=" + std::to_wstring(blockPxQ) + L" 期望=" + std::to_wstring(pxBlock) +
            L" fromRegistry=" + std::to_wstring(blockFromReg ? 1 : 0));
  gate.Check(L"块比吸附格口小（B4k 双真源语义）", blockPxQ < gridX,
        L"block=" + std::to_wstring(blockPxQ) + L" grid=" + std::to_wstring(gridX));
  // ---- D24（用户实测：「应该吸附在网格中间而不是右上」）----
  //   判据 = 块的**左留白**必须等于 (格口 − 块)/2（水平居中），且纵向留白 = kCollapsedTopPadDip。
  //   实测依据：真实桌面 .lnk 图标在同一格口内左留白 17px = (95−60)/2（见证据目录 B4k-align）。
  //   ⚠ 这条是"防回到贴左上角"的回归断言 —— 首版正是贴左上（左留白 0）被用户当场发现。
  {
    const auto& l0 = widget.layout();
    const POINT a0 = widget.anchorForTest();
    const int gotPadX = l0.icon.left - a0.x;
    const int gotPadY = l0.icon.top - a0.y;
    gate.Check(L"块在格口内水平居中（左留白 = (格口−块)/2）",
          gotPadX == expPadX,
          L"实测左留白=" + std::to_wstring(gotPadX) + L" 期望=" + std::to_wstring(expPadX) +
              L"（格口=" + std::to_wstring(gridX) + L" 块=" + std::to_wstring(blockPxQ) +
              L" anchor.x=" + std::to_wstring(a0.x) + L" icon.left=" +
              std::to_wstring(l0.icon.left) + L"）");
    gate.Check(L"块在格口内纵向留白 = kCollapsedTopPadDip（不贴顶也不居中）",
          gotPadY == pxTopPad,
          L"实测上留白=" + std::to_wstring(gotPadY) + L" 期望=" + std::to_wstring(pxTopPad));
    gate.Check(L"块右缘不越出格口（居中后仍整格内）",
          (l0.icon.right - a0.x) <= gridX,
          L"块右缘距格左=" + std::to_wstring(l0.icon.right - a0.x) + L" 格口宽=" +
              std::to_wstring(gridX));
    // ---- D25（用户实测：「在最左侧会出现这种情况」+「把文字固定位置」）----
    //   标签中心必须**恒定等于块中心**，不得因靠边夹取而偏移。
    //   旧实现把标签矩形夹进工作区，靠边时矩形钉在边界、文字又在矩形内居中
    //   ⇒ 文字相对块右偏（实测最左侧场景偏 13px）。这条断言把"恒定对准"钉死。
    // ---- D39：标签宽度改为**收进正方形包围盒**（否则会被窗口裁掉）----
    //   ⚠ 这条与 D25 的"标签中心 == 块中心"是**同一件事的两种表现**：
    //     D25 要求"不因靠边夹取而偏移"（禁止夹进**工作区**）；D39 则要求标签宽度
    //     不得超过**窗口**（否则硬裁 + 文字缺字）。两者都保住"中心对准"。
    gate.Check(L"D39 标签宽度 = 包围盒宽度（收进窗口，不硬裁）",
          (l0.labelRect.right - l0.labelRect.left) == expColW,
          L"标签宽=" + std::to_wstring(l0.labelRect.right - l0.labelRect.left) + L" 期望=" +
              std::to_wstring(expColW));
    gate.Check(L"标签中心 == 块中心（不因靠边夹取而偏移）",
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
  gate.Check(L"窗口未被搬到 (0,0)（KI-055 回归）", !(r0.left == 0 && r0.top == 0),
        L"位置=(" + std::to_wstring(r0.left) + L"," + std::to_wstring(r0.top) + L")");
  gate.Check(L"窗口可见", IsWindowVisible(widget.hwnd()) != FALSE, L"");
  const long long f0 = widget.frameCount();
  gate.Check(L"首绘已发生（帧计数 > 0）", f0 > 0, L"frames=" + std::to_wstring(f0));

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
    gate.Check(L"收起态窗口 == 布局包围盒（渲染原点一致）",
          rr.left == ll.widget.left && rr.top == ll.widget.top &&
              (rr.right - rr.left) == (ll.widget.right - ll.widget.left) &&
              (rr.bottom - rr.top) == (ll.widget.bottom - ll.widget.top),
          L"win=" + RectStr(rr) + L" widget=" + RectStr(ll.widget));
    // ⚠ D24：块在包围盒内**水平居中**
    //   ⚠ D39：包围盒改为正方形后，**顶边不再等于块顶** —— 块与标签整体在正方形内
    //     垂直居中（内容高 85 == 边长 85 时恰好相等，但公式必须按"居中"写，
    //     否则一旦 S 或内容高变化，这条断言就会绑死一个巧合）。
    gate.Check(L"块矩形在窗口内水平居中（D24）",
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
      gate.Check(L"D39 收起态内容在正方形包围盒内垂直居中（上下留白差 ≤1px）", dlt <= 1,
            L"上=" + std::to_wstring(up) + L" 下=" + std::to_wstring(down) + L" 差=" +
                std::to_wstring(dlt));
    }
    RECT wk = mf::WorkAreaForPoint(POINT{0, 0});
    gate.Check(L"收起态窗口整体在工作区内",
          rr.left >= wk.left && rr.top >= wk.top && rr.right <= wk.right && rr.bottom <= wk.bottom,
          L"win=" + RectStr(rr) + L" work=" + RectStr(wk));
  }

  // ================= ② 展开态 =================
  gate.Row(L"\n## 展开态");
  {
    // 同纪律：先执行副作用，再断言
    const bool ch = widget.SetExpanded(true);
    const bool isExp = widget.expanded();
    gate.Check(L"SetExpanded(true) 生效", ch && isExp,
          std::wstring(L"changed=") + (ch ? L"1" : L"0"));
    // D74（2026-10-25 用户要求）：任何截图/录屏都必须能看到挂件。
    DWORD aff = 0;
    const bool got = GetWindowDisplayAffinity(widget.hwnd(), &aff) != FALSE;
    gate.Check(L"D74 挂件可被截图（WDA_NONE）", got && aff == WDA_NONE,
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
    gate.Check(L"B7b-2 鼠标移到条目格上 ⇒ hoverIndex 指向该格", h1 == 1,
          L"hover=" + std::to_wstring(h1));
    gate.Check(L"B7b-2 鼠标移到面板留白处 ⇒ hoverIndex 清空", h2 == -1,
          L"hover=" + std::to_wstring(h2));
  }
  // ---- B7b-3（F7 / D19）：运行中指示点 ----
  //   分两层验：① 判定口径（纯函数，不依赖机器上真的在跑什么）；
  //   ② 接线（快照 → RenderItem.running → 轮询生命周期）。
  //   实际采集只验证当前探针自身。其余判断用显式快照，不依赖其他进程。
  {
    wchar_t self[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    gate.Check(L"F7 进程快照包含正在运行的探针自身",
               length > 0 && length < ARRAYSIZE(self) &&
               mf::ProcessWatcher::IsRunning(mf::ProcessWatcher::TrackableExeName(self),
                                             mf::ProcessWatcher::Snapshot()), L"");
    // ① 口径：exe 按文件名（大小写不敏感）；文档 / URL / 无扩展名 ⇒ 不跟踪
    const std::wstring kExePath = L"C:/Windows/System32/Notepad.EXE";
    gate.Check(L"F7 口径：.exe 取文件名（小写）",
          mf::ProcessWatcher::TrackableExeName(kExePath) == L"notepad.exe",
          mf::ProcessWatcher::TrackableExeName(kExePath));
    gate.Check(L"F7 口径：文档不跟踪", mf::ProcessWatcher::TrackableExeName(L"C:/a/b.txt").empty(),
          L"");
    gate.Check(L"F7 口径：URL 不跟踪",
          mf::ProcessWatcher::TrackableExeName(L"https://example.com/x").empty(), L"");
    gate.Check(L"F7 口径：文件夹不跟踪",
          mf::ProcessWatcher::TrackableExeName(L"C:/Windows").empty(), L"");
    gate.Check(L"F7 匹配：大小写不敏感且空名恒 false",
          mf::ProcessWatcher::IsRunning(L"CMD.EXE", {L"cmd.exe", L"explorer.exe"}) &&
              !mf::ProcessWatcher::IsRunning(L"", {L"cmd.exe"}),
          L"");

    // ② 接线：探针条目里 cmd.exe / notepad.exe 都是"跟踪目标"（文档类条目不存在，属负向）
    widget.SetRunningSet({L"cmd.exe"});
    const int runningCmd = widget.runningCountForTest();
    widget.SetRunningSet({});
    const int runningNone = widget.runningCountForTest();
    gate.Check(L"F7 接线：快照含 cmd.exe ⇒ 恰好 1 个条目点亮", runningCmd == 1,
          L"n=" + std::to_wstring(runningCmd));
    gate.Check(L"F7 接线：空快照 ⇒ 无指示点", runningNone == 0, L"n=" + std::to_wstring(runningNone));

    // ③ 生命周期：展开时轮询开、收起即停（UI-v8 §11.2「静止停止」）
    const bool pollingExpanded = widget.processPollingForTest();
    widget.SetExpanded(false);
    const bool stopped = !widget.processPollingForTest();
    widget.SetExpanded(true);            // 复原，后续段落仍在展开态
    const bool pollingAgain = widget.processPollingForTest();
    gate.Check(L"F7 生命周期：展开态在轮询", pollingExpanded, L"");
    gate.Check(L"F7 生命周期：收起后轮询停止", stopped, L"");
    gate.Check(L"F7 生命周期：再次展开恢复轮询", pollingAgain, L"");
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
    gate.Check(L"展开态窗口尺寸 == 并集包围盒尺寸（与展开方向无关）",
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
    gate.Check(L"展开态窗口尺寸 == 面板尺寸（D32 方形口径：2×留白 + 3×格边长，面板为正方形）",
          (r1.right - r1.left) == fW && (r1.bottom - r1.top) == fH,
          L"实测=" + RectStr(r1) + L" 期望=" + std::to_wstring(fW) + L"x" + std::to_wstring(fH) +
              L"（注入桌面格步=" + std::to_wstring(pxStepX) + L"x" + std::to_wstring(pxStepY) +
              L" → 方形格边长=" + std::to_wstring(pxStepSq) + L" 留白=" + std::to_wstring(expM) + L"）");
  }
  // ⚠ 窗口位置必须**等于并集包围盒**（不是锚点）：渲染器的画面原点就是 layout.widget，
  //   二者不一致会导致整张图平移 —— 用户截图实证的"向上翻转后面板只剩一行可见"就是这个。
  {
    const auto& l0 = widget.layout();
    gate.Check(L"窗口位置 == 并集包围盒（画面原点一致）",
          r1.left == l0.widget.left && r1.top == l0.widget.top,
          L"win=(" + std::to_wstring(r1.left) + L"," + std::to_wstring(r1.top) + L") widget=(" +
              std::to_wstring(l0.widget.left) + L"," + std::to_wstring(l0.widget.top) + L")");
    gate.Check(L"图标在窗口内（锚点未被平移）",
          l0.icon.left >= l0.widget.left && l0.icon.top >= l0.widget.top &&
              l0.icon.right <= l0.widget.right && l0.icon.bottom <= l0.widget.bottom,
          L"icon=" + RectStr(l0.icon) + L" widget=" + RectStr(l0.widget));
  }
  // B4k：锚点语义 = 吸附格（anchorForTest）；展开/收起都不得移动锚点。
  //   （旧断言用 win.left == icon.left —— 标签外扩后不成立，改为与锚点记录比对。）
  {
    const POINT aExp = widget.anchorForTest();
    gate.Check(L"展开态锚点未动（吸附格左上角不变）",
          widget.layout().icon.left == aExp.x && widget.layout().icon.top == aExp.y,
          L"锚点=(" + std::to_wstring(aExp.x) + L"," + std::to_wstring(aExp.y) +
              L") 展开 icon=(" + std::to_wstring(widget.layout().icon.left) + L"," +
              std::to_wstring(widget.layout().icon.top) + L")");
  }
  gate.Check(L"layout.perPage = 9", widget.layout().perPage == 9, L"perPage=" + std::to_wstring(widget.layout().perPage));
  gate.Check(L"layout.itemsOnPage = 9", widget.layout().itemsOnPage == 9,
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
    gate.Check(L"面板格距 == 格边长（横向，逐像素）", s > 0 && pitchX == s,
          L"pitchX=" + std::to_wstring(pitchX) + L" 格边长=" + std::to_wstring(s));
    // ⚠ 方形口径：探针注入的是**非方形**桌面格步（95×128 = 真机同值）⇒ 引擎必须取 min 得 95，
    //   故纵向节距也必须是 95（**不是** 128）。这条正是"忘了取 min"的判别点。
    gate.Check(L"面板格距 == 格边长（纵向，逐像素；D33 方形 ⇒ 两轴同一个排版量）", s > 0 && pitchY == s,
          L"pitchY=" + std::to_wstring(pitchY) + L" 格边长=" + std::to_wstring(s));
    // D33：格距由排版常量决定 ⇒ 与"旧契约 pitch"不再是契约关系，故不断言两者不等；
    //   改为断言"格距 == kTileStepDip 落屏值"（上方两条已覆盖），这里只报数值备查。
    gate.Row(L"     旧契约 pitch（仅备查，D33 起无契约关系）=" + std::to_wstring(oldPitch));
    gate.Check(L"格子是正方形（横向节距 == 纵向节距）", pitchX > 0 && pitchX == pitchY,
          L"pitchX=" + std::to_wstring(pitchX) + L" pitchY=" + std::to_wstring(pitchY));
    gate.Check(L"格子本身是正方形（格宽 == 格高）",
          (L.cells[0].right - L.cells[0].left) == (L.cells[0].bottom - L.cells[0].top),
          L"cell0=" + RectStr(L.cells[0]));
    // 格子带在面板内居中（同一份 M ⇒ 左右/上下留白各自相等）
    const RECT p = L.panel;
    const int leftGap = L.cells[0].left - p.left;
    const int rightGap = p.right - L.cells[2].right;
    const int colTop = L.cells[0].top - p.top;
    const int colBot = p.bottom - L.cells[6].bottom;
    gate.Check(L"格子带在面板内居中（左右留白相等）", leftGap == rightGap,
          L"左=" + std::to_wstring(leftGap) + L" 右=" + std::to_wstring(rightGap));
    gate.Check(L"格子带在面板内居中（上下留白相等）", colTop == colBot,
          L"上=" + std::to_wstring(colTop) + L" 下=" + std::to_wstring(colBot));
    gate.Check(L"四边留白两轴相等（上下 == 左右；用户「保持上下和左右距离相等」）",
          L.cellMarginPx == L.cellMarginYPx && leftGap == colTop,
          L"Mx=" + std::to_wstring(L.cellMarginPx) + L" My=" + std::to_wstring(L.cellMarginYPx) +
              L" 左留白=" + std::to_wstring(leftGap) + L" 上留白=" + std::to_wstring(colTop));
    gate.Check(L"面板是正方形（大框：面板宽 == 面板高；用户「让大框…是正方形的」）",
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
      gate.Check(L"格边距 == max(kPadMinDip, ⌈(格边长−内容块高)/2⌉)（D36：边距 == 内容居中偏移）",
            L.cellMarginPx == expMv,
            L"实报 M=" + std::to_wstring(L.cellMarginPx) + L" 期望=" + std::to_wstring(expMv) +
                L" S=" + std::to_wstring(s) + L" 内容块高=" + std::to_wstring(contentH) +
                L"(图标=" + std::to_wstring(pxBlock) + L"+间隙=" + std::to_wstring(gapPx) +
                L"+名称=" + std::to_wstring(linePx) + L")");
      gate.Check(L"格内图标偏移 == 格边距（同一份 M ⇒ 图标可贴面板边）",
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
      gate.Check(L"D36 展开态内容上下留白相等（内容包络在面板内垂直居中）", dTB == 0,
            L"上留白=" + std::to_wstring((int)top) + L" 下留白=" + std::to_wstring((int)bot) +
                L" 差=" + std::to_wstring(dTB) + L" (格高=" + std::to_wstring((int)cellHpx) +
                L" 内容块高=" +
                std::to_wstring((int)mf::Renderer::ContentBlockHeightPx(sc)) + L")");
      // 左右留白：内容包络的左缘由"首列图标左缘"、右缘由"末列图标右缘"决定；
      //   两者都由同一个 M 与同一个格内偏移推出 ⇒ 恒等。这里断言的是**接线**：
      //   格内横向偏移必须等于面板边距（否则左右就不等，实测过 左20/右40 的历史故障）。
      gate.Check(L"D36 展开态内容左右留白相等（格内横向偏移 == 面板边距）",
            L.cellOffsetPx == L.cellMarginPx,
            L"图标左留白=" + std::to_wstring(L.cellOffsetPx) + L" M=" +
                std::to_wstring(L.cellMarginPx));
    }
    gate.Row(L"     格距接线：注入桌面格步=" + std::to_wstring(pxStepX) + L"x" + std::to_wstring(pxStepY) +
        L" → 方形格边长=" + std::to_wstring(s) + L" 面板格距=" + std::to_wstring(pitchX) + L"x" +
        std::to_wstring(pitchY) + L" 四边留白=" + std::to_wstring(L.cellMarginPx));
    // TEMP-DIAG（内边距收紧期临时）：把引擎那两个函数的**原始返回**打出来，定位"为什么 M 不降"。
    {
      int m1 = -1, m2 = -1;
      const int w1 = mf::LayoutEngine::PanelWidthPx(3, 95, pxBlock, dpi, &m1);
      const int h1 = mf::LayoutEngine::PanelHeightPx(3, 95, pxBlock, dpi, &m2);
      const int minPx = mf::LayoutEngine::ScaleDip(mf::LayoutEngine::kPadMinDip, dpi);
      const int padPx2 = (int)((double)mf::LayoutEngine::kPadDip * (double)dpi / 96.0);
      gate.Row(L"     诊断kPad: kPadDip=" + std::to_wstring(mf::LayoutEngine::kPadDip) +
          L" kPadMinDip=" + std::to_wstring(mf::LayoutEngine::kPadMinDip) +
          L" → padPx(截断)=" + std::to_wstring(padPx2) + L" minPadPx=" + std::to_wstring(minPx) +
          L" | PanelWidthPx(3,95,g,120)=" + std::to_wstring(w1) + L" M=" + std::to_wstring(m1) +
          L" | PanelHeightPx=" + std::to_wstring(h1) + L" M=" + std::to_wstring(m2) +
          L" | need=⌈(95−" + std::to_wstring(pxBlock) + L")/2⌉=" +
          std::to_wstring((95 - pxBlock + 1) / 2));
    }
  }
  // ================= ③ 命中表四态 =================
  gate.Row(L"\n## 命中表（设计-v4 §7.6）");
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
    gate.Check(L"命中：图标块（收起态）", hpc == mf::FolderWindow::HitPart::IconTile,
          L"点=(" + std::to_wstring(pIconC.x) + L"," + std::to_wstring(pIconC.y) + L") 命中=" +
              std::to_wstring((int)hpc));
    if (wasExpanded) {
      widget.SetExpanded(true);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    }
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pCell, &idx);
    gate.Check(L"命中：条目格（格内左上）", hp == mf::FolderWindow::HitPart::Cell && idx == 0,
          L"idx=" + std::to_wstring(idx));
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pCellMid, &idx);
    gate.Check(L"命中：条目格（格中心，图标区也归格）",
          hp == mf::FolderWindow::HitPart::Cell && idx == 0, L"idx=" + std::to_wstring(idx));
  }
  {
    const mf::FolderWindow::HitPart hp = widget.HitTestPart(pGap, &idx);
    // 按用户口径：**面板矩形内任何位置都算"内部"**，包括四个角（圆角不参与命中）。
    gate.Check(L"命中：面板空白（面板内、不在任何条目格上）", hp == mf::FolderWindow::HitPart::Panel,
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
    gate.Check(L"未命中：窗口外", hp == mf::FolderWindow::HitPart::None, L"");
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
    gate.Check(L"收起态：同一屏幕点只命中图标块",
          collapsed && a == mf::FolderWindow::HitPart::IconTile &&
              b == mf::FolderWindow::HitPart::None,
          L"块内点=(" + std::to_wstring(pIconNow.x) + L"," + std::to_wstring(pIconNow.y) +
              L") icon=" + RectStr(iconNow));
  }

  // ================= ④ 收起回包围盒 =================
  gate.Row(L"\n## 收起回退");
  RECT r2 = widget.rect();
  gate.Check(L"D39 收起态窗口回正方形包围盒",
        (r2.right - r2.left) == expColW && (r2.bottom - r2.top) == expColH,
        L"实测=" + RectStr(r2) + L" 期望=" + std::to_wstring(expColW) + L"x" +
            std::to_wstring(expColH));
  gate.Check(L"收起态锚点与初始一致（可持久化）", r2.left == r0.left && r2.top == r0.top,
        L"实测=(" + std::to_wstring(r2.left) + L"," + std::to_wstring(r2.top) + L")");

  // ================= ④-b B4j 接线：吸附格口尺寸源 = 桌面格口查询 =================
  // 注入 96 步长 ⇒ 查询值必为 96 DIP 缩放后。B4k 起格口只做**吸附基准**（不再是块尺寸），
  //   本段断言"吸附格 == 格口查询值"（CollapsedSizeForTest 语义相应收窄）。
  gate.Row(L"\n## B4j 吸附格口尺寸源（桌面格口接线）");
  {
    int wantPx = 0; bool wantShell = false;
    mf::QueryWidgetIconSizePx(dpi, &wantPx, &wantShell);
    int gotPx = 0; bool gotShell = false;
    widget.CollapsedSizeForTest(&gotPx, &gotShell);
    gate.Check(L"查询值有效（96 注入 → 96 DIP 缩放后）", wantShell && wantPx == gridX,
          L"wantPx=" + std::to_wstring(wantPx) + L" fromShell=" + (wantShell ? L"1" : L"0"));
    gate.Check(L"吸附格口 == 格口查询值（接线已接上）", gotPx == wantPx,
          L"collapsedPx=" + std::to_wstring(gotPx) + L" wantPx=" + std::to_wstring(wantPx));
    gate.Check(L"尺寸来源标记 fromShell=1（不是回退常量巧合）", gotShell,
          L"collapsedFromShell=" + std::to_wstring(gotShell ? 1 : 0));
  }

  // ================= ④-c B4k 接线：块尺寸源 = 桌面图标图形（注册表） =================
  gate.Row(L"\n## B4k 块尺寸源（桌面图标图形接线）");
  {
    int wantPx = 0; bool wantReg = false;
    mf::QueryDesktopIconGraphicSizePx(dpi, &wantPx, &wantReg);
    int gotPx = 0; bool gotReg = false;
    widget.BlockSizeForTest(&gotPx, &gotReg);
    gate.Check(L"图形查询值有效（48 注入 → 48 DIP 缩放后）", wantReg && wantPx == pxBlock,
          L"wantPx=" + std::to_wstring(wantPx) + L" fromRegistry=" +
              std::to_wstring(wantReg ? 1 : 0));
    gate.Check(L"块尺寸 == 图形查询值（接线已接上）", gotPx == wantPx,
          L"blockPx=" + std::to_wstring(gotPx) + L" wantPx=" + std::to_wstring(wantPx));
    const auto& lay = widget.layout();
    gate.Check(L"标签矩形在块正下方（gap=4 DIP），宽度收进正方形包围盒（D39）",
          lay.hasLabel && lay.labelRect.top == lay.icon.bottom + pxLabelGap &&
              (lay.labelRect.right - lay.labelRect.left) == expColW,
          L"label=" + RectStr(lay.labelRect) + L" icon.bottom=" +
              std::to_wstring(lay.icon.bottom) + L" gap=" + std::to_wstring(pxLabelGap));
  }

  // ================= ④-d B4k：SetLabel 更新标签（含清空 = 无标签）=================
  gate.Row(L"\n## B4k 标签更新（SetLabel）");
  {
    widget.SetLabel(L"测试名ABC");
    RECT ra = widget.rect();
    gate.Check(L"D39 SetLabel 后包围盒仍为正方形（宽度不随标签变化）", (ra.right - ra.left) == expColW,
          L"win=" + RectStr(ra));
    widget.SetLabel(L"");
    RECT rb = widget.rect();
    // ⚠ D39：**无标签时包围盒也保持正方形**（不再退化为块尺寸的 60 方块）——
    //   否则"有/无标签"两端形状不同，收起动画又会遇到"到不了端点"的同类问题。
    gate.Check(L"D39 清空标签后收起包围盒仍 = 正方形（不塌回块尺寸）",
          (rb.right - rb.left) == expColW && (rb.bottom - rb.top) == expColH,
          L"win=" + RectStr(rb) + L" 期望=" + std::to_wstring(expColW) + L" 正方形");
    widget.SetLabel(L"文件夹");   // 恢复默认，后续段落继续用带标签状态
    RECT rc = widget.rect();
    gate.Check(L"D39 恢复默认标签后包围盒复原（仍正方形）", (rc.right - rc.left) == expColW &&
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
  gate.Row(L"\n## D25 标签中心恒定对准块");
  {
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    { const POINT a = widget.anchorForTest(); const RECT wk = mf::WorkAreaForPoint(a);
      widget.DragBy(POINT{(wk.left + 2) - a.x, 0}); }   // 推到锚点可到达的最左处
    const auto& lL = widget.layout();
    const POINT aL = widget.anchorForTest();
    gate.Check(L"贴左时标签中心 == 块中心（恒等式，任何 anchor.x 都成立）",
          // D39：同上的 1px 取整容差（标签宽=格口为奇数时与偶数块宽差 0.5px）
          llabs((long long)(lL.labelRect.left + lL.labelRect.right) -
                (long long)(lL.icon.left + lL.icon.right)) <= 1,
          L"anchor.x=" + std::to_wstring(aL.x) + L" 标签=(" + std::to_wstring(lL.labelRect.left) +
              L"," + std::to_wstring(lL.labelRect.right) + L") 块=(" +
              std::to_wstring(lL.icon.left) + L"," + std::to_wstring(lL.icon.right) + L")");
    gate.Check(L"贴左时块仍在格口内水平居中",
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
      gate.Check(L"D39 贴左时标签左右留白相等且中心对准块（夹取会破坏该等式）",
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
  gate.Row(L"\n## D25 超长标签：末尾省略号截断");
  {
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    widget.SetLabel(L"这是一个非常非常非常长的文件夹名字用来测试超长截断行为ABCDEFG");
    const auto& lc = widget.layout();
    const RECT lr = lc.labelRect;
    // 渲染到内存缓冲（走产品渲染路径），检查标签矩形右侧外是否有白字像素
    RenderSurface surf;
    const bool rendered = widget.RenderToSurface(1.0, &surf);
    gate.Check(L"超长标签渲染成功", rendered, L"");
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
      gate.Check(L"超长名字不溢出标签右缘（已按末尾省略号截断）", outside == 0,
            L"标签右缘外可见像素=" + std::to_wstring(outside) + L"  band x∈[" +
                std::to_wstring(x0) + L"," + std::to_wstring(x1) + L") surf=" +
                std::to_wstring(surf.w) + L"x" + std::to_wstring(surf.h));
    }
    widget.SetLabel(L"文件夹");   // 复位
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
  }
}
}  // namespace mf::probe
