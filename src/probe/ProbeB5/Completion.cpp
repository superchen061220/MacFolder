#include "probe/ProbeB5/Fixture.h"
#include "common/Util.h"

namespace mf::probe::b5tests {
void Cases::Completion(const std::vector<b5::Item>& init) {
  // N-03 / N-05：只派发复制完成消息，不靠鼠标移动、重绘或手动取队列来定稿。
  {
    w.SetPage(0);
    w.SetModel({init[1], init[0]}, ownedRoot);
    w.undoStackClearForTest();
    w.SortModel(true);
    constexpr UINT ready = FolderWindow::kDropReadyMessage;
    MSG msg{};
    while (PeekMessageW(&msg, w.hwnd(), ready, ready, PM_REMOVE)) DispatchMessageW(&msg);
    const auto source = MakeFile(sandbox + L"\\src\\inserted.txt", "INSERTED");
    const auto copy = ownedRoot + L"\\inserted.txt";
    const bool accepted = w.AcceptDropFiles({source}, 1);
    const double start = NowMs();
    bool notified = false;
    while (accepted && NowMs() - start < 3000) {
      if (PeekMessageW(&msg, w.hwnd(), ready, ready, PM_REMOVE)) {
        DispatchMessageW(&msg);
        notified = true;
        break;
      }
      Sleep(5);
    }
    std::vector<std::wstring> disk;
    gate.Check(L"N-05 空闲窗口收到完成消息并自动保存副本路径",
          notified && w.model().size() == 3 && w.model()[1].path == copy &&
          w.model()[1].ownedCopy && !w.model()[1].placeholderId &&
          ReadPersistedOrder(store, &disk) && disk == Paths(w.model()));
    if (!notified) w.PumpDropCompletions();  // 单独判定后续的撤销用例
    const std::vector<std::wstring> expected{init[1].path, copy, init[0].path};
    gate.Check(L"N-03 撤销排序只恢复原有项的相对顺序，新项保留插入位置",
          w.Undo() && Paths(w.model()) == expected && ReadContent(copy) == "INSERTED");
    gate.Check(L"N-03 撤销后仍持久化全部条目", ReadPersistedOrder(store, &disk) && disk == expected);
  }

  {
    w.SetModel({init[0]}, ownedRoot);
    w.undoStackClearForTest();
    w.SortModel(true);
    const auto src = MakeFile(sandbox + L"\\src\\pending-p1.txt", "P1");
    const bool accepted = w.AcceptDropFiles({src}, -1);
    std::vector<std::wstring> disk;
    gate.Check(L"P1 占位不写盘", accepted && ReadPersistedOrder(store, &disk) &&
          disk == std::vector<std::wstring>{init[0].path});
    gate.Check(L"P1 复制中拒绝移除且不入栈", accepted &&
          !w.InvokeMenuItem(1, FolderWindow::kMenuRemoveRef) && w.undoDepth() == 1);
    FolderConfig pending;
    b5::ToConfig(w.model(), &pending);
    gate.Check(L"P1 复制期间另存也跳过占位", pending.items.size() == 1 &&
          pending.items.front().path == init[0].path && pending.items.front().order == 0);
    w.SortModel(true);
    const double start = NowMs();
    while (accepted && w.pendingDropCopies() == 0 && NowMs() - start < 3000) Sleep(5);
    w.PumpDropCompletions();
    gate.Check(L"P1 完成后撤销只还原排序", w.Undo() && w.model().size() == 2 &&
          w.model()[1].ownedCopy && !w.model()[1].placeholderId);
  }

  {
    w.SetModel({init[0], init[1], init[2]}, ownedRoot);
    w.undoStackClearForTest();
    const auto target = w.model()[1].itemId;
    const auto neighbor = w.model()[2].itemId;
    const bool shifted = w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    gate.Check(L"P1 菜单目标移位仍修改原条目", shifted &&
          w.InvokeMenuItem(1, FolderWindow::kMenuRename, target) && w.model().size() == 2 &&
          w.model()[0].itemId == target && !w.model()[0].display.empty() &&
          w.model()[1].display == init[2].display);
    gate.Check(L"P1 菜单目标消失不移除邻居", w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef) &&
          !w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef, target) &&
          w.model().size() == 1 && w.model()[0].itemId == neighbor);
  }

  // 排序记录覆盖的是占位阶段，撤销时必须保留后来完成的副本信息。
  {
    w.SetModel({init[1], init[0]}, ownedRoot);
    w.undoStackClearForTest();
    const auto src = MakeFile(sandbox + L"\\src\\during-sort.txt", "DONE");
    const auto copy = ownedRoot + L"\\during-sort.txt";
    const bool accepted = w.AcceptDropFiles({src}, -1);
    w.SortModel(true);
    const double start = NowMs();
    while (accepted && w.pendingDropCopies() == 0 && NowMs() - start < 3000) Sleep(5);
    w.PumpDropCompletions();
    const std::vector<std::wstring> expected{init[1].path, init[0].path, copy};
    std::vector<std::wstring> disk;
    gate.Check(L"N-03 复制中排序，完成后撤销不会复活占位",
          accepted && w.Undo() && Paths(w.model()) == expected && w.model()[2].ownedCopy &&
          !w.model()[2].missing && !w.model()[2].placeholderId && ReadContent(copy) == "DONE");
    gate.Check(L"N-03 撤销后磁盘保留副本路径", ReadPersistedOrder(store, &disk) && disk == expected);
  }

  // N-06：先拖 Z 再拖 A 到最前面。落点、名称顺序和复制完成的先后都不决定添加顺序。
  {
    w.SetModel({}, ownedRoot);
    w.undoStackClearForTest();
    const auto z = MakeFile(sandbox + L"\\src\\z-added.txt", "Z");
    const auto a = MakeFile(sandbox + L"\\src\\a-added.txt", "A");
    const bool accepted = w.AcceptDropFiles({z}, 0) && w.AcceptDropFiles({a}, 0);
    const double start = NowMs();
    while (accepted && w.model().size() == 2 && NowMs() - start < 5000 &&
           (w.model()[0].placeholderId || w.model()[1].placeholderId)) {
      Sleep(5);
      w.PumpDropCompletions();
    }
    const std::vector<std::wstring> added{ownedRoot + L"\\z-added.txt", ownedRoot + L"\\a-added.txt"};
    const std::vector<std::wstring> named{added[1], added[0]};
    std::vector<std::wstring> disk;
    gate.Check(L"N-06 新拖入项按名称排序为 A、Z", accepted &&
          w.InvokePanelMenuItem(FolderWindow::kPanelMenuSortByName) && Paths(w.model()) == named);
    gate.Check(L"N-06 按添加顺序恢复 Z、A，并保存副本路径",
          w.InvokePanelMenuItem(FolderWindow::kPanelMenuSortByAdded) && Paths(w.model()) == added &&
          ReadPersistedOrder(store, &disk) && disk == added);
    gate.Check(L"N-06 撤销添加顺序排序恢复 A、Z", w.Undo() && Paths(w.model()) == named &&
          ReadPersistedOrder(store, &disk) && disk == named);
  }
}

}  // namespace mf::probe::b5tests
