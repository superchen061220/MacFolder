#include "probe/ProbeB5/Fixture.h"
#include "b5/OleDrop.h"
#include "common/Util.h"
#include "ui/FolderWindow/Internal.h"
#include <shlobj.h>
#include <wrl/client.h>

namespace mf::probe::b5tests {
void Cases::DropCopy() {
  // ---------------------------------------------------------------------
  // A2 · 拖入：占位条目 ≤300ms + 后台复制 + 落盘
  // ---------------------------------------------------------------------
  {
    // 用 DropTarget 的**真实实现**走一遍（SimulateDrop 内部就是 DragEnter → Drop）
    std::wstring derr;
    const bool registered = w.RegisterDropTarget(&derr);
    gate.Check(L"A2 前置：RegisterDragDrop 成功（分层窗口上也能注册）", registered,
          registered ? L"" : derr);

    // 拖到第 2 格左半边 ⇒ 插入位 1
    // 拖到第 2 个格子的左半边 ⇒ 插入位 1（格矩形取自产品布局的 cells[]）
    const RECT cell = w.layout().cellCount > 1 ? w.layout().cells[1] : RECT{0, 0, 1, 1};
    const POINT dropPt{cell.left + 4, cell.top + 4};

    // 空 OLE 数据缓存不提供 CF_HDROP，在可插入的格子上也应始终拒绝。
    Microsoft::WRL::ComPtr<IDataObject> empty;
    const HRESULT hr = CreateDataCache(nullptr, CLSID_NULL, IID_PPV_ARGS(empty.GetAddressOf()));
    auto* dropTarget = w.dropTarget();
    const POINTL pt{dropPt.x, dropPt.y};
    DWORD enter = DROPEFFECT_COPY, over = DROPEFFECT_COPY;
    const bool rejected = SUCCEEDED(hr) && empty && dropTarget &&
        dropTarget->DragEnter(empty.Get(), 0, pt, &enter) == S_OK &&
        dropTarget->DragOver(0, pt, &over) == S_OK &&
        enter == DROPEFFECT_NONE && over == DROPEFFECT_NONE;
    if (dropTarget) dropTarget->DragLeave();
    gate.Check(L"A2 非文件拖入后 DragOver 仍拒绝", rejected);

    // 效果协商：仅当源端允许 COPY 时接受，MOVE/LINK/NONE 必须拒绝且清高亮、不调用 OnDropFiles
    {
      struct FakeHost final : b5::DropHost {
        int highlight = -1;
        int dropCalls = 0;
        b5::DropTargetInfo QueryDropTargetInfo(POINT, bool) const override {
          b5::DropTargetInfo info;
          info.isPanel = true;
          info.cell = 1;
          info.itemCount = 3;
          return info;
        }
        bool OnDropFiles(const std::vector<std::wstring>&, int) override {
          ++dropCalls;
          return true;
        }
        void OnDropHighlight(int insertionIndex) override { highlight = insertionIndex; }
      };
      FakeHost fakeHost;
      b5::DropTarget target(&fakeHost, nullptr);
      Microsoft::WRL::ComPtr<IDataObject> fileObj;
      fileObj.Attach(new b5::FileDataObject({sandbox + L"\\src\\eff.lnk"}, DROPEFFECT_COPY));
      DWORD effCopy = 0, effBoth = 0;
      const bool okCopy = target.SimulateDrop(fileObj.Get(), dropPt, &effCopy, DROPEFFECT_COPY);
      const bool okBoth = target.SimulateDrop(fileObj.Get(), dropPt, &effBoth,
                                              DROPEFFECT_COPY | DROPEFFECT_MOVE);
      gate.Check(L"A2 OLE 拖入效果协商：允许 COPY 或 COPY|MOVE 仅返回 COPY",
                 okCopy && effCopy == DROPEFFECT_COPY &&
                 okBoth && effBoth == DROPEFFECT_COPY && fakeHost.dropCalls == 2);

      DWORD effMoveSim = DROPEFFECT_MOVE;
      const bool okMoveSim = target.SimulateDrop(fileObj.Get(), dropPt, &effMoveSim, DROPEFFECT_MOVE);
      DWORD effMoveDirect = DROPEFFECT_MOVE;
      DWORD effLinkDirect = DROPEFFECT_LINK;
      DWORD effNoneDirect = DROPEFFECT_NONE;
      DWORD enterCopy = DROPEFFECT_COPY;
      DWORD overMove = DROPEFFECT_MOVE;
      const bool overCleared =
          target.DragEnter(fileObj.Get(), 0, pt, &enterCopy) == S_OK &&
          enterCopy == DROPEFFECT_COPY && fakeHost.highlight >= 0 &&
          target.DragOver(0, pt, &overMove) == S_OK &&
          overMove == DROPEFFECT_NONE && fakeHost.highlight == -1;
      target.DragLeave();
      const bool directRejected =
          target.Drop(fileObj.Get(), 0, pt, &effMoveDirect) == S_OK && effMoveDirect == DROPEFFECT_NONE &&
          target.Drop(fileObj.Get(), 0, pt, &effLinkDirect) == S_OK && effLinkDirect == DROPEFFECT_NONE &&
          target.Drop(fileObj.Get(), 0, pt, &effNoneDirect) == S_OK && effNoneDirect == DROPEFFECT_NONE;
      gate.Check(L"A2 OLE 拖入效果协商：MOVE/LINK/NONE 均拒绝且 DragOver 降级清高亮",
                 !okMoveSim && effMoveSim == DROPEFFECT_NONE &&
                 overCleared && directRejected && fakeHost.dropCalls == 2);
    }

    const std::wstring newFile = MakeFile(sandbox + L"\\src\\dragged.lnk", "LNK-CONTENT");

    // ⚠ 这里刻意不走 b5::DropTarget（它需要真实 IDataObject）；但为了**不另写一份实现**，
    //   我们调用宿主侧的同一个入口 AcceptDropFiles —— 也就是 DropTarget::Drop 真正调的那一个。
    const size_t before = w.model().size();
    const double t0 = NowMs();
    b5::DropTargetInfo infoAtDrop = w.QueryDropTargetInfo(dropPt, false);
    const int ins = b5::InsertionIndexFor(infoAtDrop, false);
    // 期望的插入位由**落点自身**决定：落在第 2 个格子的左半边 ⇒ 插到第 1 项之前。
    //   （第一版拿 `before`（总条目数=9）当期望值，是拿"表有多长"去比"插在哪"—— 判据本身写错了。）
    const bool onCell1 = infoAtDrop.cell == 1;
    const bool accepted = w.AcceptDropFiles({newFile}, ins);
    const double tAccept = NowMs() - t0;

    gate.Check(L"A2 拖入：落点被接受", accepted);
    gate.Check(L"A2 拖入：落点确实被识别为第 2 个条目格", onCell1,
          L"cell=" + std::to_wstring(infoAtDrop.cell) + L" panel=" + std::to_wstring(infoAtDrop.isPanel) +
              L" icon=" + std::to_wstring(infoAtDrop.isIconTile));
    gate.Check(L"A2 拖入：**占位条目在 ≤300ms 内出现**", tAccept <= 300.0,
          L"实际 " + std::to_wstring((int)tAccept) + L"ms（含落判定）");
    gate.Check(L"A2 拖入：占位条目立刻可见（条目数 +1）", w.model().size() == before + 1,
          L"before=" + std::to_wstring(before) + L" after=" + std::to_wstring(w.model().size()));
    // ⚠ 这条断言第一版写成了 `ins >= 0 && ins == before ? true : ins == before` ——
    //   三元表达式两侧其实同一个条件，等于只看 ins == before，真正的"插入位有效"根本没验。
    //   现在拆成两条：插入位必须有效（≥0），且必须等于落点算出来的那个位置。
    gate.Check(L"A2 拖入：插入位有效（落点可判定）", ins >= 0, L"插入位=" + std::to_wstring(ins));
    gate.Check(L"A2 拖入：插入位 == 落点格号（第 2 格左半边 ⇒ 1）", ins == 1,
          L"插入位=" + std::to_wstring(ins) + L" 期望=1");

    // 等后台复制完成（产品里由消息泵驱动；这里直接驱动同一个取样函数）
    const double t1 = NowMs();
    while (w.pendingDropCopies() == 0 && NowMs() - t1 < 5000) {
      Sleep(10);
    }
    w.PumpDropCompletions();

    auto target = [&]() -> const b5::Item* {
      for (const auto& m : w.model())
        if (_wcsicmp(m.sourcePath.c_str(), newFile.c_str()) == 0) return &m;
      return nullptr;
    }();
    gate.Check(L"A2 拖入：复制完成（能找到该条目）", target != nullptr);
    if (target) {
      gate.Check(L"A2 拖入：`.lnk` 被**复制进 owned**（桌面原件保留、不移动）",
            b5::IsUnderRoot(target->path, ownedRoot) && Exists(target->path) && Exists(newFile),
            target->path);
      gate.Check(L"A2 拖入：条目不再处于失效/占位态", !target->missing);
    }
    std::vector<std::wstring> disk;
    gate.Check(L"A2 拖入：落盘可回读", ReadPersistedOrder(store, &disk));
    gate.Check(L"A2 拖入：**落盘正确**（磁盘条目数 == 界面条目数）", disk.size() == w.model().size(),
          L"disk=" + std::to_wstring(disk.size()) + L" ui=" + std::to_wstring(w.model().size()));

    // 对抗性：拖一个不存在的路径 ⇒ 不接受、不留残渣
    const size_t n2 = w.model().size();
    const bool bad = w.AcceptDropFiles({sandbox + L"\\src\\__missing__.lnk"}, 0);
    gate.Check(L"A2 拖入：不存在的路径被拒绝（不产生占位残渣）", !bad && w.model().size() == n2, L"");
    // 文件夹：§7.9 本版忽略（加入子文件夹是 v2），必须**不接受**而不是建一个怪条目
    const std::wstring folder = sandbox + L"\\src\\a-folder";
    CreateDirectoryW(folder.c_str(), nullptr);
    const bool folderAccepted = w.AcceptDropFiles({folder}, 0);
    gate.Check(L"A2 拖入：文件夹按 §7.9 忽略（本版无子文件夹功能）", !folderAccepted &&
              w.model().size() == n2,
          L"");

    // ---- 2026-11-01 修复回归：跨页拖入的插入位必须换算成**全局下标** ----
    //   修前 `AcceptDropFiles` 把 `InsertionIndexFor` 返回的**页内**缝隙号直接当全局下标
    //   ⇒ 第 2 页及以后拖入的文件被插到第 1 页的对应位置。
    {
      const std::vector<b5::Item> savedModel = w.model();
      const int savedPage = w.page();
      std::vector<b5::Item> many;
      for (int i = 0; i < 12; ++i) {
        b5::Item it;
        it.path = ownedRoot + L"\\p" + std::to_wstring(i) + L".lnk";
        it.sourcePath = it.path;
        it.ownedCopy = true;
        many.push_back(std::move(it));
      }
      w.SetModel(many, ownedRoot);
      w.SetGrid(GridSpec{3, 3});
      w.SetExpanded(true);
      w.RelayoutAndRedraw();
      const int perPage = (int)w.layout().perPage;   // 容量（不是 itemsOnPage：最后一页会变小）
      gate.Check(L"A2 跨页前置：3×3 下 12 项确实分成两页", perPage > 0 && (int)many.size() > perPage,
            L"perPage=" + std::to_wstring(perPage));
      if (perPage > 0 && (int)many.size() > perPage) {
        w.SetPage(1);
        // 只改变第二页首项名称，像素也必须跟着变化。仅验证启动下标会漏掉画错页。
        while (w.animating()) { w.TickAnimation(); Sleep(1); }
        RenderSurface beforeFrame, after;
        const bool gotBefore = w.RenderToSurface(1.0, &beforeFrame);
        auto renamed = many;
        renamed[perPage].display = L"Second page";
        w.SetModel(renamed, ownedRoot);
        const bool gotAfter = w.RenderToSurface(1.0, &after);
        gate.Check(L"A2 第 2 页首项改名后渲染内容同步变化",
                   gotBefore && gotAfter && w.page() == 1 && beforeFrame.w == after.w &&
                   beforeFrame.h == after.h && beforeFrame.bgra != after.bgra, L"");
        w.SetModel(many, ownedRoot);
        const RECT c0 = w.layout().cells[0];
        b5::DropTargetInfo in2 = w.QueryDropTargetInfo(POINT{c0.left + 4, c0.top + 4}, false);
        const int ins2 = b5::InsertionIndexFor(in2, false);
        gate.Check(L"A2 跨页前置：第 2 页首格左半边 ⇒ 页内插入位 0", ins2 == 0,
              L"ins=" + std::to_wstring(ins2));
        const std::wstring crossFile = MakeFile(sandbox + L"\\src\\cross-page.txt", "X");
        const bool acc2 = w.AcceptDropFiles({crossFile}, ins2);
        const std::wstring atBase = ((size_t)perPage < w.model().size())
                                        ? w.model()[(size_t)perPage].sourcePath
                                        : std::wstring(L"<越界>");
        const bool landed = acc2 && (int)w.model().size() == (int)many.size() + 1 &&
                            (size_t)perPage < w.model().size() &&
                            _wcsicmp(atBase.c_str(), crossFile.c_str()) == 0;
        gate.Check(L"A2 跨页拖入：插入位换算为全局下标（落在第 2 页首格，不是第 1 页）", landed,
              L"size=" + std::to_wstring(w.model().size()) + L" perPage=" +
                  std::to_wstring(perPage) + L" page=" + std::to_wstring(w.page()) +
                  L" atBase=" + atBase + L" want=" + crossFile);
        // 同一口径的另一半：**格号 → 条目下标**也必须按容量换算（修前第 2 页第 1 格
        // 会指向 `1*itemsOnPage+0`，即第 1 页的第 4 项）。
        w.LaunchCell(0, false);
        gate.Check(L"A2 跨页：第 2 页第 1 格指向全局第 perPage 项（不是第 1 页第 4 项）",
              w.lastLaunchedItemIndex() == perPage,
              L"lastLaunched=" + std::to_wstring(w.lastLaunchedItemIndex()) + L" 期望=" +
                  std::to_wstring(perPage));
        // 等后台复制收尾，避免把线程留给后面的用例
        const double tc = NowMs();
        while (w.pendingDropCopies() == 0 && NowMs() - tc < 3000) Sleep(10);
        w.PumpDropCompletions();
        w.SetPage(0);
        w.SetExpanded(false);
        while (w.animating()) { w.TickAnimation(); Sleep(1); }
        const auto link = MakeFile(sandbox + L"\\src\\append-page.lnk", "LNK");
        const bool appended = w.AcceptDropFiles({link}, (int)w.model().size());
        const double started = NowMs();
        while (w.pendingDropCopies() == 0 && NowMs() - started < 3000) Sleep(10);
        w.PumpDropCompletions();
        const bool stayedClosed = !w.expanded();
        w.SetExpanded(true);
        gate.Check(L"A2 收起态追加快捷方式后下次展开显示新条目所在页",
                   appended && stayedClosed && w.layout().page == 1 &&
                   !w.model().empty() && w.model().back().sourcePath == link, L"");
      }
      w.SetPage(savedPage);
      w.SetModel(savedModel, ownedRoot);
      w.RelayoutAndRedraw();
    }

    w.UnregisterDropTarget();
  }

  // ---------------------------------------------------------------------
  // A2 · 路径安全（2026-10-25 P2 回归）
  // ---------------------------------------------------------------------
  {
    gate.Check(L"A2 路径安全：owned 子目录判定为真", b5::IsUnderRoot(L"C:\\owned\\a.txt", L"C:\\owned"));
    gate.Check(L"A2 路径安全：`..` 不能穿透 owned 根",
          !b5::IsUnderRoot(L"C:\\owned\\..\\Windows\\a.exe", L"C:\\owned"));
    gate.Check(L"A2 路径安全：前缀相近但不是子目录",
          !b5::IsUnderRoot(L"C:\\ownedX\\a.txt", L"C:\\owned"));
  }
}

void Cases::Isolation() {
  // ---------------------------------------------------------------------
  // A2 · 多窗口隔离（2026-10-25 P1 回归）
  //   两个窗口各自拖入一个文件：完成队列必须按窗口隔离，且结果按稳定的占位 id
  //   对回原条目。旧实现用进程级 g_copyDone + 数组下标 ⇒ A 会把 B 的结果写进
  //   A 的第 0 项（本段会同时报红）。
  // ---------------------------------------------------------------------
  {
    ConfigStore sa, sb;
    sa.path = sandbox + L"\\a.json";
    sb.path = sandbox + L"\\b.json";
    sa.EnsurePrimaryFolder().id = L"g-01";
    sb.EnsurePrimaryFolder().id = L"g-02";
    const std::wstring rootA = sandbox + L"\\owned-a";
    const std::wstring rootB = sandbox + L"\\owned-b";

    FolderWindow wa, wb;
    const bool ca = wa.Create(hInst, 700, 300);
    const bool cb = wb.Create(hInst, 800, 300);
    Quiesce(&wa);
    Quiesce(&wb);
    if (ca && cb) {
      wa.SetModel({}, rootA);
      wb.SetModel({}, rootB);
      wa.SetPersistHook([&sa] { return &sa.EnsurePrimaryFolder(); }, [&sa] { return sa.SaveAtomic(); });
      wb.SetPersistHook([&sb] { return &sb.EnsurePrimaryFolder(); }, [&sb] { return sb.SaveAtomic(); });

      const std::wstring fa = MakeFile(sandbox + L"\\src\\only-a.txt", "A");
      const std::wstring fb = MakeFile(sandbox + L"\\src\\only-b.txt", "B");
      const bool da = wa.AcceptDropFiles({fa}, 0);
      const bool db = wb.AcceptDropFiles({fb}, 0);
      gate.Check(L"A2 多窗口：两个窗口都接受拖入", da && db);

      const double t0 = NowMs();
      while (wa.pendingDropCopies() + wb.pendingDropCopies() < 2 && NowMs() - t0 < 5000) {
        Sleep(10);
      }
      // 故意先只泵 A，再泵 B：旧实现会让 A 一次取走两个结果。
      wa.PumpDropCompletions();
      wb.PumpDropCompletions();

      auto hasLeaf = [](const FolderWindow& w, const wchar_t* leaf) {
        for (const auto& m : w.model()) {
          if (LeafName(m.path) == leaf || LeafName(m.sourcePath) == leaf) return true;
        }
        return false;
      };
      gate.Check(L"A2 多窗口：A 只拿到自己的结果（不串窗）", hasLeaf(wa, L"only-a.txt") && !hasLeaf(wa, L"only-b.txt"),
            L"A 条目数=" + std::to_wstring(wa.model().size()));
      gate.Check(L"A2 多窗口：B 只拿到自己的结果（不串窗）", hasLeaf(wb, L"only-b.txt") && !hasLeaf(wb, L"only-a.txt"),
            L"B 条目数=" + std::to_wstring(wb.model().size()));
    } else {
      gate.Check(L"A2 多窗口：两个窗口创建成功", false, L"Create 返回 false");
    }
  }

  // ---------------------------------------------------------------------
  // Batch 13（B13-04 / B13-05）：外拖接入 StartDragOut + Undo 跨按下身份校验
  // ---------------------------------------------------------------------
  {
    ConfigStore s;
    s.path = sandbox + L"\\b13-drag.json";
    s.EnsurePrimaryFolder().id = L"g-b13";
    const std::wstring root = sandbox + L"\\owned-b13";
    CreateDirectoryW(root.c_str(), nullptr);

    const std::wstring fa = MakeFile(root + L"\\a.txt", "A");
    const std::wstring fb = MakeFile(root + L"\\b.txt", "B");
    const std::wstring fc = MakeFile(root + L"\\c.txt", "C");
    const std::wstring fd = MakeFile(root + L"\\d.txt", "D");

    FolderWindow fw;
    const bool created = fw.Create(hInst, 360, 220);
    Quiesce(&fw);
    if (created) {
      b5::Item ia, ib, ic, id;
      ia.itemId = 101; ia.path = fa; ia.sourcePath = fa; ia.display = L"A"; ia.ownedCopy = true;
      ib.itemId = 102; ib.path = fb; ib.sourcePath = fb; ib.display = L"B"; ib.ownedCopy = true;
      ic.itemId = 103; ic.path = fc; ic.sourcePath = fc; ic.display = L"C"; ic.ownedCopy = true;
      id.itemId = 104; id.path = fd; id.sourcePath = fd; id.display = L"D"; id.ownedCopy = true;
      fw.SetModel({ia, ib, ic, id}, root);
      fw.SetPersistHook([&s] { return &s.EnsurePrimaryFolder(); }, [&s] { return s.SaveAtomic(); });
      fw.SetExpanded(true);
      while (fw.animating()) { fw.TickAnimation(); Sleep(1); }
      fw.RelayoutAndRedraw();

      auto lpFor = [&](POINT sc) -> LPARAM {
        POINT c = sc;
        ScreenToClient(fw.hwnd(), &c);
        return (LPARAM)(((unsigned short)c.y << 16) | (unsigned short)c.x);
      };
      auto cellCenter = [&](int cell) -> POINT {
        const RECT r = fw.layout().cells[(size_t)cell];
        return POINT{r.left + (r.right - r.left) / 2, r.top + (r.bottom - r.top) / 2};
      };

      // ① B13-04：按住第 0 格拖出展开面板 → 触发一次 StartDragOut，取消后模型与撤销栈不变
      int dragOutCalls = 0;
      std::vector<std::wstring> dragOutPaths;
      DWORD dragOutAllowed = 0;
      fw.SetDragOutRunnerForTest([&](const std::vector<std::wstring>& paths, DWORD allowed,
                                     DWORD* rawOut) {
        ++dragOutCalls;
        dragOutPaths = paths;
        dragOutAllowed = allowed;
        if (rawOut) *rawOut = DROPEFFECT_NONE;
        return b5::DropEffect::None;
      });
      const size_t undoBefore = fw.undoDepth();
      const POINT p0 = cellCenter(0);
      const POINT pOut{fw.layout().panel.right + 48, p0.y};
      SendMessageW(fw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lpFor(p0));
      SendMessageW(fw.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, lpFor(pOut));
      SendMessageW(fw.hwnd(), WM_LBUTTONUP, 0, lpFor(pOut));
      fw.SetDragOutRunnerForTest({});
      gate.Check(L"B13-04 拖出面板接入 StartDragOut 且取消后模型与撤销栈不变",
                 dragOutCalls == 1 && dragOutPaths.size() == 1 && dragOutPaths[0] == fa &&
                 dragOutAllowed == b5::InitialEffectForDragOut(true) &&
                 fw.model().size() == 4 && fw.model()[0].path == fa &&
                 fw.undoDepth() == undoBefore,
                 L"calls=" + std::to_wstring(dragOutCalls));

      // ② B13-05（单击）：先证正常单击确实触发启动钩子；再证移除 A 后按住首格 B、
      // 期间 Undo 恢复 A，再于当前首格松手不得误启动 A
      int launchCount = 0;
      fw.SetLaunchHook([&](const b5::Item&, bool) { ++launchCount; return true; });
      const POINT baseClick = cellCenter(0);
      SendMessageW(fw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lpFor(baseClick));
      SendMessageW(fw.hwnd(), WM_LBUTTONUP, 0, lpFor(baseClick));
      const bool normalClickWorks = (launchCount == 1);
      launchCount = 0;
      const bool removed = fw.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
      fw.RelayoutAndRedraw();
      const POINT c0 = cellCenter(0);
      SendMessageW(fw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lpFor(c0));
      const bool undone = fw.Undo();
      fw.RelayoutAndRedraw();
      const POINT c0After = cellCenter(0);
      SendMessageW(fw.hwnd(), WM_LBUTTONUP, 0, lpFor(c0After));
      gate.Check(L"B13-05 按下首格 B 期间 Undo 恢复 A 后原位松手不误启动 A",
                 normalClickWorks && removed && undone && fw.model().size() == 4 &&
                 fw.model()[0].path == fa && launchCount == 0,
                 L"normalClick=" + std::to_wstring((int)normalClickWorks) +
                     L" launchCount=" + std::to_wstring(launchCount));

      // ③ B13-05（重排）：移除 A 后按住首格 B 并在面板内拖动，期间 Undo 恢复 A，松手不得误排 A
      const bool removed2 = fw.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
      fw.RelayoutAndRedraw();
      const POINT dragStart = cellCenter(0);
      const POINT dragMid = cellCenter(1);
      SendMessageW(fw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lpFor(dragStart));
      SendMessageW(fw.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, lpFor(dragMid));
      const bool undone2 = fw.Undo();
      fw.RelayoutAndRedraw();
      const POINT dropAt3 = cellCenter(3);
      SendMessageW(fw.hwnd(), WM_LBUTTONUP, 0, lpFor(dropAt3));
      gate.Check(L"B13-05 拖动 B 期间 Undo 恢复 A 后松手不误排 A（A 仍在首位、B 移至 C 后）",
                 removed2 && undone2 && fw.model().size() == 4 &&
                 fw.model()[0].path == fa && fw.model()[1].path == fc &&
                 fw.model()[2].path == fb && fw.model()[3].path == fd,
                 fw.model().size() == 4 ? (LeafName(fw.model()[0].path) + L"," +
                                           LeafName(fw.model()[1].path) + L"," +
                                           LeafName(fw.model()[2].path) + L"," +
                                           LeafName(fw.model()[3].path)) : L"bad-size");

      // ④ B13-06（B5 模型变化）：生长动画期按下首格 B，按住跨越终帧期间 Undo 恢复 A，同格松手不误启动 A
      {
        FolderWindow fwAnim;
        const bool okAnim = fwAnim.Create(hInst, 360, 220);
        int animLaunch = 0;
        bool rmGrow = false, animGrow = false, undoGrow = false;
        if (okAnim) {
          fwAnim.SetModel({ia, ib, ic, id}, root);
          fwAnim.SetPersistHook([&s] { return &s.EnsurePrimaryFolder(); }, [&s] { return s.SaveAtomic(); });
          fwAnim.SetLaunchHook([&](const b5::Item&, bool) { ++animLaunch; return true; });
          fwAnim.SetExpanded(true);
          while (fwAnim.animating()) { fwAnim.TickAnimation(); Sleep(1); }
          rmGrow = fwAnim.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
          fwAnim.SetExpanded(false);
          while (fwAnim.animating()) { fwAnim.TickAnimation(); Sleep(1); }
          fwAnim.SetExpanded(true);
          Sleep(230);
          fwAnim.TickAnimation();
          animGrow = fwAnim.animating();
          const RECT gr0 = fwAnim.layout().cells[0];
          const POINT g0{gr0.left + (gr0.right - gr0.left) / 2, gr0.top + (gr0.bottom - gr0.top) / 2};
          auto lpAnim = [&](POINT sc) -> LPARAM {
            POINT c = sc;
            ScreenToClient(fwAnim.hwnd(), &c);
            return (LPARAM)(((unsigned short)c.y << 16) | (unsigned short)c.x);
          };
          SendMessageW(fwAnim.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lpAnim(g0));
          while (fwAnim.animating()) { fwAnim.TickAnimation(); Sleep(1); }
          undoGrow = fwAnim.Undo();
          fwAnim.RelayoutAndRedraw();
          const RECT gr0After = fwAnim.layout().cells[0];
          const POINT g0After{gr0After.left + (gr0After.right - gr0After.left) / 2,
                              gr0After.top + (gr0After.bottom - gr0After.top) / 2};
          SendMessageW(fwAnim.hwnd(), WM_LBUTTONUP, 0, lpAnim(g0After));
        }
        gate.Check(L"B13-06 生长排队点击期间 Undo 改模型后同格松手不误启动新首位条目",
                   okAnim && rmGrow && animGrow && undoGrow && animLaunch == 0 &&
                   fwAnim.model().size() == 4 && fwAnim.model()[0].path == fa,
                   L"animGrow=" + std::to_wstring((int)animGrow) +
                       L" launchCount=" + std::to_wstring(animLaunch));
      }

      // ⑤ B13-04（跨页外拖）：第 1 页拖动首项期间翻至第 2 页再移出面板，仍按稳定 ID 发起外拖
      {
        std::vector<b5::Item> ten;
        for (int i = 0; i < 10; ++i) {
          b5::Item it;
          it.itemId = 200u + (uint64_t)i;
          it.path = (i == 0) ? fa : MakeFile(root + L"\\p" + std::to_wstring(i) + L".txt", "X");
          it.sourcePath = it.path;
          it.display = L"P" + std::to_wstring(i);
          it.ownedCopy = true;
          ten.push_back(std::move(it));
        }
        fw.SetModel(std::move(ten), root);
        if (!fw.expanded()) {
          fw.SetExpanded(true);
          while (fw.animating()) { fw.TickAnimation(); Sleep(1); }
        }
        fw.SetPage(0);
        while (fw.animating()) { fw.TickAnimation(); Sleep(1); }
        fw.RelayoutAndRedraw();
        int crossDragCalls = 0;
        std::wstring crossPath;
        fw.SetDragOutRunnerForTest([&](const std::vector<std::wstring>& paths, DWORD,
                                       DWORD* rawOut) {
          ++crossDragCalls;
          if (!paths.empty()) crossPath = paths[0];
          if (rawOut) *rawOut = DROPEFFECT_NONE;
          return b5::DropEffect::None;
        });
        const POINT s0 = cellCenter(0);
        const POINT s1 = cellCenter(1);
        SendMessageW(fw.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lpFor(s0));
        SendMessageW(fw.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, lpFor(s1));
        fw.SetPage(1);
        fw.RelayoutAndRedraw();
        const POINT pOut2{fw.layout().panel.right + 48, s0.y};
        SendMessageW(fw.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, lpFor(pOut2));
        SendMessageW(fw.hwnd(), WM_LBUTTONUP, 0, lpFor(pOut2));
        fw.SetDragOutRunnerForTest({});
        gate.Check(L"B13-04 拖动期间翻至下一页后移出面板仍按稳定 ID 发起外拖",
                   crossDragCalls == 1 && crossPath == fa,
                   L"calls=" + std::to_wstring(crossDragCalls) + L" path=" + LeafName(crossPath));
      }

      // ⑥ 拖放优化回归（#1 防自拖 / #2 拦截占位缺失 / #3 去重 / #4 目录后缀 / #5 跨窗转移 / #6 悬停展开 / #7 rightHalf / #10 effect 回读）
      {
        // #4 目录后缀 .exe 不得误判为可执行文件
        const bool dirExeSafe =
            b5::DecideIngest(L"C:\\tmp\\folder.exe", true, false) == b5::IngestAction::AskFolder &&
            b5::DecideIngest(L"C:\\tmp\\app.exe", false, false) == b5::IngestAction::AddExeEntry &&
            b5::DecideIngest(L"C:\\tmp\\link-to-dir.lnk", true, false) == b5::IngestAction::CopyIntoOwned;
        gate.Check(L"OPT-#4 目录带 .exe 后缀按目录处理，不误判为可执行条目", dirExeSafe);

        // #7 rightHalf：格子左半区与正中心归左，右半区归 cell+1
        fw.SetPage(0);
        while (fw.animating()) { fw.TickAnimation(); Sleep(1); }
        fw.RelayoutAndRedraw();
        const RECT c1 = fw.layout().cells[1];
        const b5::DropTargetInfo leftInfo = fw.QueryDropTargetInfo(POINT{c1.left + 4, c1.top + 4}, false);
        const b5::DropTargetInfo midInfo = fw.QueryDropTargetInfo(
            POINT{c1.left + (c1.right - c1.left) / 2, c1.top + 4}, false);
        const b5::DropTargetInfo rightInfo = fw.QueryDropTargetInfo(POINT{c1.right - 4, c1.top + 4}, false);
        gate.Check(L"OPT-#7 rightHalf：左半区与中线插入格前，右半区插入格后",
                   leftInfo.cell == 1 && !leftInfo.rightHalf &&
                   b5::InsertionIndexFor(leftInfo, leftInfo.rightHalf) == 1 &&
                   midInfo.cell == 1 && !midInfo.rightHalf &&
                   b5::InsertionIndexFor(midInfo, midInfo.rightHalf) == 1 &&
                   rightInfo.cell == 1 && rightInfo.rightHalf &&
                   b5::InsertionIndexFor(rightInfo, rightInfo.rightHalf) == 2);

        // #2 缺失条目与占位条目禁止发起外拖
        int blockedCalls = 0;
        fw.SetDragOutRunnerForTest([&](const std::vector<std::wstring>&, DWORD, DWORD* rawOut) {
          ++blockedCalls;
          if (rawOut) *rawOut = DROPEFFECT_NONE;
          return b5::DropEffect::None;
        });
        b5::Item missIt;
        missIt.path = sandbox + L"\\src\\opt-missing.txt";
        missIt.sourcePath = missIt.path;
        missIt.ownedCopy = true;
        missIt.missing = true;
        b5::Item phIt;
        phIt.path = fa;
        phIt.sourcePath = fa;
        phIt.ownedCopy = true;
        phIt.missing = true;
        phIt.placeholderId = 9999;
        fw.SetModel({missIt, phIt}, root);
        const bool dragMissing = fw.StartDragOut(0);
        const bool dragPh = fw.StartDragOut(1);
        fw.SetDragOutRunnerForTest({});
        gate.Check(L"OPT-#2 缺失条目与复制中占位条目均禁止外拖",
                   !dragMissing && !dragPh && blockedCalls == 0);

        // #3 同源路径重复拖入（同批重复 + 已有条目重复）均去重
        const std::wstring dupExe = MakeFile(sandbox + L"\\src\\opt-dedup.exe", "MZ");
        fw.SetModel({}, root);
        const bool firstBatch = fw.AcceptDropFiles({dupExe, dupExe}, 0);
        const double td = NowMs();
        while (fw.pendingDropCopies() == 0 && NowMs() - td < 3000) Sleep(10);
        fw.PumpDropCompletions();
        const size_t afterFirst = fw.model().size();
        const bool secondDup = fw.AcceptDropFiles({dupExe}, 0);
        gate.Check(L"OPT-#3 同源路径重复拖入自动去重（同批与跨批均不重复添加）",
                   firstBatch && afterFirst == 1 && !secondDup && fw.model().size() == 1);

        // #1 防自拖：从本窗口发起拖出再拖回本窗口必须返回 NONE 且不新增条目
        std::wstring regErr;
        const bool regSelf = fw.RegisterDropTarget(&regErr);
        Microsoft::WRL::ComPtr<b5::FileDataObject> selfObj;
        selfObj.Attach(new b5::FileDataObject({dupExe}, b5::kDragOutAllowedDefault));
        b5::DragOutContext selfCtx;
        selfCtx.sourceHwnd = fw.hwnd();
        selfCtx.ownedCopy = false;
        selfCtx.itemPath = dupExe;
        selfCtx.dataObj = selfObj.Get();
        DWORD selfEff = DROPEFFECT_COPY;
        bool selfAccepted = true;
        {
          b5::ActiveDragOutScope scope(&selfCtx);
          const POINT pPanel{fw.layout().panel.left + 20, fw.layout().panel.top + 20};
          selfAccepted = fw.dropTarget()->SimulateDrop(selfObj.Get(), pPanel, &selfEff,
                                                       b5::kDragOutAllowedDefault);
        }
        gate.Check(L"OPT-#1 防自拖：本窗口拖出回落自身返回 NONE 且不重复加入",
                   regSelf && !selfAccepted && selfEff == DROPEFFECT_NONE && fw.model().size() == 1);

        // #5 跨 MacFolder 窗口转移：默认 MOVE 零拷贝移入目标；按 Ctrl 为 COPY 双边保留
        {
          ConfigStore sDst;
          sDst.path = sandbox + L"\\opt-dst.json";
          sDst.EnsurePrimaryFolder();
          const std::wstring dstRoot = sandbox + L"\\opt-dst-owned";
          CreateDirectoryW(dstRoot.c_str(), nullptr);
          FolderWindow fwDst;
          const bool okDst = fwDst.Create(hInst, 620, 220);
          bool moveOk = false, copyOk = false;
          if (okDst) {
            fwDst.SetModel({}, dstRoot);
            fwDst.SetPersistHook([&sDst] { return &sDst.EnsurePrimaryFolder(); },
                                 [&sDst] { return sDst.SaveAtomic(); });
            fwDst.SetExpanded(true);
            while (fwDst.animating()) { fwDst.TickAnimation(); Sleep(1); }
            fwDst.RelayoutAndRedraw();
            std::wstring errDst;
            fwDst.RegisterDropTarget(&errDst);
            const POINT dstPt{fwDst.layout().panel.left + 24, fwDst.layout().panel.top + 24};

            // 5a: 默认 MOVE（无 Ctrl）
            const std::wstring srcOwned1 = MakeFile(root + L"\\xfer-move.lnk", "MOVE-DATA");
            Microsoft::WRL::ComPtr<b5::FileDataObject> objMove;
            objMove.Attach(new b5::FileDataObject({srcOwned1}, b5::kDragOutAllowedDefault));
            b5::DragOutContext ctxMove;
            ctxMove.sourceHwnd = fw.hwnd();
            ctxMove.ownedCopy = true;
            ctxMove.itemPath = srcOwned1;
            ctxMove.dataObj = objMove.Get();
            DWORD effMove = DROPEFFECT_NONE;
            {
              b5::ActiveDragOutScope scope(&ctxMove);
              fwDst.dropTarget()->SimulateDrop(objMove.Get(), dstPt, &effMove,
                                               b5::kDragOutAllowedDefault, 0);
            }
            moveOk = effMove == DROPEFFECT_MOVE && ctxMove.transferredInProcess &&
                     !Exists(srcOwned1) && fwDst.model().size() == 1 &&
                     b5::IsUnderRoot(fwDst.model()[0].path, dstRoot) &&
                     Exists(fwDst.model()[0].path);

            // 5b: 按住 Ctrl → COPY（目标复制，源保留）
            const std::wstring srcOwned2 = MakeFile(root + L"\\xfer-copy.lnk", "COPY-DATA");
            Microsoft::WRL::ComPtr<b5::FileDataObject> objCopy;
            objCopy.Attach(new b5::FileDataObject({srcOwned2}, b5::kDragOutAllowedDefault));
            b5::DragOutContext ctxCopy;
            ctxCopy.sourceHwnd = fw.hwnd();
            ctxCopy.ownedCopy = true;
            ctxCopy.itemPath = srcOwned2;
            ctxCopy.dataObj = objCopy.Get();
            DWORD effCopy = DROPEFFECT_NONE;
            {
              b5::ActiveDragOutScope scope(&ctxCopy);
              fwDst.dropTarget()->SimulateDrop(objCopy.Get(), dstPt, &effCopy,
                                               b5::kDragOutAllowedDefault, MK_CONTROL);
            }
            const double tWait = NowMs();
            while (fwDst.pendingDropCopies() == 0 && NowMs() - tWait < 3000) Sleep(10);
            fwDst.PumpDropCompletions();
            copyOk = effCopy == DROPEFFECT_COPY && !ctxCopy.transferredInProcess &&
                     Exists(srcOwned2) && fwDst.model().size() == 2;
            fwDst.UnregisterDropTarget();
          }
          gate.Check(L"OPT-#5 跨 MacFolder 转移：默认 MOVE 搬移文件，按 Ctrl 退回 COPY 保留源件",
                     okDst && moveOk && copyOk,
                     L"move=" + std::to_wstring((int)moveOk) + L" copy=" + std::to_wstring((int)copyOk));
        }

        // #6 折叠态拖入悬停 500ms 自动展开，真实 DragLeave 后自动收起
        {
          fw.SetExpanded(false);
          while (fw.animating()) { fw.TickAnimation(); Sleep(1); }
          fw.RelayoutAndRedraw();
          const RECT tile = fw.layout().icon;
          const POINTL tilePt{tile.left + (tile.right - tile.left) / 2,
                              tile.top + (tile.bottom - tile.top) / 2};
          const std::wstring hoverFile = MakeFile(sandbox + L"\\src\\opt-hover.lnk", "H");
          Microsoft::WRL::ComPtr<b5::FileDataObject> hoverObj;
          hoverObj.Attach(new b5::FileDataObject({hoverFile}, DROPEFFECT_COPY));
          DWORD effEnter = DROPEFFECT_COPY;
          fw.dropTarget()->DragEnter(hoverObj.Get(), 0, tilePt, &effEnter);
          SendMessageW(fw.hwnd(), WM_TIMER, folder_detail::kDropHoverExpandTimerId, 0);
          const bool expandedOnHover = fw.expanded();
          while (fw.animating()) { fw.TickAnimation(); Sleep(1); }
          fw.dropTarget()->DragLeave();
          const bool collapsedOnLeave = !fw.expanded();
          while (fw.animating()) { fw.TickAnimation(); Sleep(1); }
          gate.Check(L"OPT-#6 折叠态拖入悬停自动展开，DragLeave 未放下自动收起",
                     effEnter == DROPEFFECT_COPY && expandedOnHover && collapsedOnLeave);
        }

        // #10 FileDataObject::SetData 捕获 CFSTR_PERFORMEDDROPEFFECT / LOGICALPERFORMEDDROPEFFECT
        {
          Microsoft::WRL::ComPtr<b5::FileDataObject> effObj;
          effObj.Attach(new b5::FileDataObject({dupExe}, b5::kDragOutAllowedDefault));
          auto writeDword = [&](const wchar_t* fmtName, DWORD val) -> bool {
            FORMATETC fe{};
            fe.cfFormat = (CLIPFORMAT)RegisterClipboardFormatW(fmtName);
            fe.dwAspect = DVASPECT_CONTENT;
            fe.lindex = -1;
            fe.tymed = TYMED_HGLOBAL;
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
            if (!g) return false;
            auto* p = (DWORD*)GlobalLock(g);
            if (!p) { GlobalFree(g); return false; }
            *p = val;
            GlobalUnlock(g);
            STGMEDIUM sm{};
            sm.tymed = TYMED_HGLOBAL;
            sm.hGlobal = g;
            return SUCCEEDED(effObj->SetData(&fe, &sm, TRUE));
          };
          const bool w1 = writeDword(CFSTR_PERFORMEDDROPEFFECT, DROPEFFECT_COPY);
          const bool w2 = writeDword(CFSTR_LOGICALPERFORMEDDROPEFFECT, DROPEFFECT_MOVE);
          DWORD perf = 0, logical = 0;
          const bool r1 = effObj->ReadPerformedDropEffect(&perf);
          const bool r2 = effObj->ReadLogicalPerformedDropEffect(&logical);
          const b5::DropEffect resOwned = b5::ResolveDragOutEffect(
              DROPEFFECT_COPY, r2, logical, r1, perf, b5::kDragOutAllowedDefault);
          const b5::DropEffect resRef = b5::ResolveDragOutEffect(
              DROPEFFECT_COPY, r2, logical, r1, perf, DROPEFFECT_COPY);
          gate.Check(L"OPT-#10 SetData 捕获并优先解析 LogicalPerformedDropEffect 且受允许掩码约束",
                     w1 && w2 && r1 && r2 && perf == DROPEFFECT_COPY && logical == DROPEFFECT_MOVE &&
                     resOwned == b5::DropEffect::Move && resRef == b5::DropEffect::Copy);
        }

        // OPT-反复拖进拖出不累积 1-/2- 标号，且真实内容冲突时显示名不泄露内部编号
        {
          const std::wstring repeatSrc = MakeFile(sandbox + L"\\src\\repeat-icon.url", "[InternetShortcut]\r\nURL=https://a\r\n");
          const std::wstring cleanOwned = root + L"\\repeat-icon.url";
          fw.SetModel({}, root);
          bool allClean = true;
          for (int round = 0; round < 3; ++round) {
            const bool acc = fw.AcceptDropFiles({repeatSrc}, 0);
            const double tw = NowMs();
            while (fw.pendingDropCopies() == 0 && NowMs() - tw < 3000) Sleep(10);
            fw.PumpDropCompletions();
            if (!acc || fw.model().size() != 1 ||
                _wcsicmp(fw.model()[0].path.c_str(), cleanOwned.c_str()) != 0 ||
                b5::DisplayNameFor(fw.model()[0]) != L"repeat-icon") {
              allClean = false;
              break;
            }
            // 模拟资源管理器未删源托管文件的 MOVE 拖出（例如桌面已有同名文件时点跳过/非优化移动）
            fw.SetDragOutRunnerForTest([](const std::vector<std::wstring>&, DWORD, DWORD* rawOut) {
              if (rawOut) *rawOut = DROPEFFECT_MOVE;
              return b5::DropEffect::Move;
            });
            const bool movedOut = fw.StartDragOut(0);
            fw.SetDragOutRunnerForTest({});
            if (!movedOut || !fw.model().empty() || !Exists(cleanOwned)) {
              allClean = false;
              break;
            }
          }
          gate.Check(L"OPT-反复拖进拖出 3 轮均复用原文件名且不产生 1-/2- 标号", allClean);

          // 真实不同内容冲突：不覆盖磁盘旧文件，但新条目显示名保留原名（不显示 1-clash）
          const std::wstring diffExisting = MakeFile(root + L"\\clash-name.lnk", "OTHER-CONTENT");
          const std::wstring diffSrc = MakeFile(sandbox + L"\\src\\clash-name.lnk", "NEW-CONTENT");
          fw.SetModel({}, root);
          const bool accClash = fw.AcceptDropFiles({diffSrc}, 0);
          const double tw2 = NowMs();
          while (fw.pendingDropCopies() == 0 && NowMs() - tw2 < 3000) Sleep(10);
          fw.PumpDropCompletions();
          gate.Check(L"OPT-真实不同内容重名时保留磁盘旧文件且面板显示名不带 1- 前缀",
                     accClash && fw.model().size() == 1 &&
                     ReadContent(diffExisting) == "OTHER-CONTENT" &&
                     _wcsicmp(fw.model()[0].path.c_str(), (root + L"\\1-clash-name.lnk").c_str()) == 0 &&
                     b5::DisplayNameFor(fw.model()[0]) == L"clash-name");
        }

        fw.UnregisterDropTarget();
      }
    } else {
      gate.Check(L"B13-04/05 夹具窗口创建成功", false, L"Create 返回 false");
    }
  }
}
}  // namespace mf::probe::b5tests
