#include "probe/DxgiCapture.h"
#include "probe/ShotCapture.h"
#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include "common/Dpi.h"
#include <algorithm>
#include <cmath>

namespace mf::probe {
void WidgetCases::DragAndSnap() {
  // ================= ⑥-b 拖动挂件本体（B4 停等点补充） =================
  gate.Row(L"\n## 拖动挂件本体");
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
    gate.Check(L"拖动后窗口整体位移 (120,60)",
          (after.left - before.left) == 120 && (after.top - before.top) == 60,
          L"before=(" + std::to_wstring(before.left) + L"," + std::to_wstring(before.top) + L") after=(" +
              std::to_wstring(after.left) + L"," + std::to_wstring(after.top) + L")");
    gate.Check(L"拖动不改变窗口尺寸", (after.right - after.left) == (before.right - before.left) &&
          (after.bottom - after.top) == (before.bottom - before.top), L"");
    // B4k/D24：锚点跟随位移；块在格口内居中 ⇒ icon.left = anchor.x + (格口−块)/2，
    //   icon.top = anchor.y + 纵向留白（不再是 icon == anchor）。
    const POINT anchorAfter = widget.anchorForTest();
    gate.Check(L"布局锚点跟着拖动走 (+120,+60)，块保持格内居中",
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
      // KI-230：即使未注入旧 CaptureService，合成背板也必须进入最终像素。
      RenderSurface clearFrame, glassFrame;
      widget.ClearBackdropForTest();
      const bool clearOk = widget.RenderToSurface(1.0, &clearFrame);
      widget.SeedBackdropForTest();
      const bool glassOk = widget.RenderToSurface(1.0, &glassFrame);
      size_t changed = 0;
      if (clearOk && glassOk && clearFrame.w == glassFrame.w && clearFrame.h == glassFrame.h) {
        for (size_t i = 0; i < glassFrame.bgra.size(); i += 4) {
          if (std::abs(int(glassFrame.bgra[i + 1]) - int(clearFrame.bgra[i + 1])) > 12) ++changed;
        }
      }
      gate.Check(L"KI-230 无旧抓屏服务时背板仍改变收起态玻璃", changed > 100,
                 L"绿通道差值超过 12 的像素=" + std::to_wstring(changed));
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
      gate.Check(L"KI-229：拖动 60px 不丢弃背板（修前每帧 geomChanged ⇒ 清空）", drops == 0,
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
      gate.Check(L"KI-229：拖动后背板仍在、且仍完整覆盖当前面板（含 24 DIP 余量）",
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
    gate.Check(L"展开态拖动：整体位移 (-80,40)",
          (expAfter.left - expBefore.left) == -80 && (expAfter.top - expBefore.top) == 40,
          L"expBefore=(" + std::to_wstring(expBefore.left) + L"," + std::to_wstring(expBefore.top) +
              L") expAfter=(" + std::to_wstring(expAfter.left) + L"," +
              std::to_wstring(expAfter.top) + L")");
    gate.Check(L"展开态拖动后面板仍完整落在工作区内",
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
    gate.Check(L"位移为 0 时位置不变", zeroBefore.left == zeroAfter.left && zeroBefore.top == zeroAfter.top,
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
      gate.Check(L"真实消息路径：小步不判拖动（阈值生效）", notDraggingYet,
            L"小步=(" + std::to_wstring(stepX) + L"," + std::to_wstring(stepY) + L") 系统拖动阈值=" +
                std::to_wstring((std::max)((int)GetSystemMetrics(SM_CXDRAG),
                                           (int)GetSystemMetrics(SM_CYDRAG))) +
                L"px 实测 dragging=" + std::to_wstring(notDraggingYet ? 0 : 1) +
                L"（=1 说明这条小步被判成了拖动：陈旧队列消息或**真实鼠标**移过窗口）");
      gate.Check(L"真实消息路径：越阈值后进入拖动", nowDragging, L"");
      gate.Check(L"真实消息路径：拖动后位置改变", afterMsg.left != beforeMsg.left ||
            afterMsg.top != beforeMsg.top,
            L"before=(" + std::to_wstring(beforeMsg.left) + L"," + std::to_wstring(beforeMsg.top) +
                L") after=(" + std::to_wstring(afterMsg.left) + L"," +
                std::to_wstring(afterMsg.top) + L")");
      gate.Check(L"真实消息路径：拖动后不触发展开（仍是收起态）", !widget.expanded(), L"expanded=0");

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
      gate.Check(L"纯点击仍能切换展开（阈值没吃掉点击）", widget.expanded() != expBeforeClick,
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
      gate.Check(L"拖动后点新位置仍能切换展开（收起态起手）", widget.expanded() != exp2,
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
        gate.Check(L"点击灵敏度：投影边距内（内容之外）也算命中块",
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
        gate.Check(L"动画期点块 → 立即反向（展开中再点一下 = 收起）", midAnim && reversedNow,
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
        gate.Check(L"拖动跟手：几何未变时跳过内容重绘（skip +1、帧数不增）",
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
  gate.Row(L"\n## B4i 桌面网格吸附（接线层：真实消息路径拖动 → 松手落点必须是格点）");
  {
    widget.SetGrid(mf::GridSpec{3, 3});
    widget.SetExpanded(false);
    while (widget.animating()) { widget.TickAnimation(); Sleep(1); }

    int stepX = 0, stepY = 0; bool fromShell = false;
    widget.GridStepForTest(&stepX, &stepY, &fromShell);
    gate.Row(L"     实测格步长=" + std::to_wstring(stepX) + L"x" + std::to_wstring(stepY) +
        L"  fromShell=" + (fromShell ? L"1（LVM_GETITEMSPACING）" : L"0（回退常量）"));
    gate.Check(L"格步长有效（> 0）", stepX > 0 && stepY > 0,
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
    gate.Check(L"拖动中自由跟手（未吸附，位置不是格点）",
          !(((duringDrag.x - wa.left) % stepX == 0) && ((duringDrag.y - wa.top) % stepY == 0)),
          L"拖动中=(" + std::to_wstring(duringDrag.x) + L"," + std::to_wstring(duringDrag.y) + L")");
    gate.Check(L"松手后锚点落在格点上（误差 0px）", onGrid,
          L"落点=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L") step=" +
              std::to_wstring(stepX) + L"x" + std::to_wstring(stepY) + L" 工作区原点=(" +
              std::to_wstring(wa.left) + L"," + std::to_wstring(wa.top) + L")");
    gate.Check(L"松手落点 == 产品吸附函数的结果（接线已接上）",
          after.x == expect.x && after.y == expect.y,
          L"实际=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L") 期望=(" +
              std::to_wstring(expect.x) + L"," + std::to_wstring(expect.y) + L")");
    gate.Check(L"吸附后图标仍完整可见（不越工作区）",
          after.x >= wa.left && after.y >= wa.top && after.x + iconPx <= wa.right &&
              after.y + iconPx <= wa.bottom,
          L"icon=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L")+" +
              std::to_wstring(iconPx) + L" work=" + RectStr(wa));
    // 负向：吸附**不得**把位置留在拖动中的那个非格点上（否则等于没吸附）
    gate.Check(L"吸附确实移动了位置（不是原样留在拖动落点）",
          !(after.x == duringDrag.x && after.y == duringDrag.y),
          L"拖动中=(" + std::to_wstring(duringDrag.x) + L"," + std::to_wstring(duringDrag.y) +
              L") 吸附后=(" + std::to_wstring(after.x) + L"," + std::to_wstring(after.y) + L")");
    // 幂等：已在格点上时再吸附一次必须**不动**（否则拖动会在格点间抖动）
    {
      const POINT again = widget.SnapForTest(after);
      gate.Check(L"吸附幂等（已在格点上再吸附不动）", again.x == after.x && again.y == after.y,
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
      gate.Check(L"S7 桌面复制初始化（常驻 duplication）", capOk, L"");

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

      gate.Check(L"吸附前抓帧（内容非空）", ok1, L"size=" + std::to_wstring(b1.size()));
      gate.Check(L"吸附后抓帧（内容非空）", ok2, L"size=" + std::to_wstring(b2.size()));
      if (ok1 && ok2) {
        const std::wstring png1 = dir + L"\\snap-01-吸附前(拖动中自由位置).png";
        const std::wstring png2 = dir + L"\\snap-02-吸附后(落在格点).png";
        std::wstring e1, e2;
        const bool p1 = mf::WriteBgraToPng(b1, w1, h1, png1, &e1);
        const bool p2 = mf::WriteBgraToPng(b2, w2, h2, png2, &e2);
        gate.Check(L"吸附前截图落盘", p1, p1 ? png1 : (L"失败: " + e1));
        gate.Check(L"吸附后截图落盘", p2, p2 ? png2 : (L"失败: " + e2));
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
          gate.Check(L"吸附前后两张截图确实不同（反假证据）", diff > 0,
                L"差异字节=" + std::to_wstring(diff) + L"/" + std::to_wstring(n));
        }
      }
      // 恢复 z 序（抓帧期间的置顶只服务于成像，见上）
      SetWindowPos(widget.hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      Sleep(150);
    }
  }
}
}  // namespace mf::probe
