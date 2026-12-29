#include "probe/ProbeB5/Fixture.h"
#include "b5/OleDrop.h"
#include "common/Util.h"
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
}
}  // namespace mf::probe::b5tests
