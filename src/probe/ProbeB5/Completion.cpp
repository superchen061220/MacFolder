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

void Cases::PendingCopies(const std::vector<b5::Item>& init) {
  auto noStaging = [&] {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((ownedRoot + L"\\.mf-*.part").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    FindClose(h);
    return false;
  };
  // P2：完成通知尚未消费时替换模型，旧任务不得发布副本或删除同名文件。
  {
    w.SetModel({}, ownedRoot);
    const auto source = MakeFile(sandbox + L"\\src\\orphan.txt", "SOURCE");
    const auto existing = MakeFile(ownedRoot + L"\\orphan.txt", "KEEP");
    const auto external = MakeFile(sandbox + L"\\src\\keep.exe", "EXTERNAL");
    const bool accepted = w.AcceptDropFiles({source, external}, 0);
    const double start = NowMs();
    while (accepted && w.pendingDropCopies() < 2 && NowMs() - start < 3000) Sleep(5);
    const bool ready = w.pendingDropCopies() == 2;
    w.SetModel({init[0]}, ownedRoot);
    w.PumpDropCompletions();
    gate.Check(L"P2 无归属结果不留下孤立副本", accepted && ready && w.model().size() == 1 &&
          !Exists(ownedRoot + L"\\1-orphan.txt") && noStaging());
    gate.Check(L"P2 保留源、外部引用和同名旧文件", ReadContent(source) == "SOURCE" &&
          ReadContent(existing) == "KEEP" && ReadContent(external) == "EXTERNAL");
  }

  {
    w.SetModel({}, ownedRoot);
    const auto src = MakeFile(sandbox + L"\\src\\late-name.txt", "NEW");
    const bool accepted = w.AcceptDropFiles({src}, 0);
    const double start = NowMs();
    while (accepted && !w.pendingDropCopies() && NowMs() - start < 3000) Sleep(5);
    const auto old = MakeFile(ownedRoot + L"\\late-name.txt", "OLD");
    w.PumpDropCompletions();
    gate.Check(L"P2 定稿前同名文件出现，另取新名且不覆盖", accepted && w.model().size() == 1 &&
          ReadContent(old) == "OLD" && ReadContent(w.model()[0].path) == "NEW" &&
          w.model()[0].path == ownedRoot + L"\\1-late-name.txt" && noStaging());
  }
  {
    FolderWindow slow;
    const bool created = slow.Create(hInst, 440, 340);
    gate.Check(L"P2 超时夹具窗口已创建", created);
    if (created) {
      Quiesce(&slow);
      slow.SetModel({}, ownedRoot);
      const auto src = MakeFile(sandbox + L"\\src\\stalled.txt", "ORIGINAL");
      auto postBarrier = std::make_shared<std::atomic_int>(0);
      slow.BeforeDropPostForTest([postBarrier] {
        postBarrier->store(1);
        const auto limit = GetTickCount64() + 3000;
        while (postBarrier->load() == 1 && GetTickCount64() < limit) Sleep(5);
      });
      const bool accepted = slow.AcceptDropFiles({src}, 0);
      const double start = NowMs();
      while (accepted && !postBarrier->load() && NowMs() - start < 3000) Sleep(5);
      gate.Check(L"P2 暂存完成但尚未发布", accepted && postBarrier->load() == 1 &&
            slow.UnfinishedDrops() == 1 && !noStaging());
      const double finish = NowMs();
      slow.FinishDropCopies(GetTickCount64() + 30);
      const double elapsed = NowMs() - finish;
      gate.Check(L"P2 超时退出有界且清除占位", elapsed < 1200 && slow.model().empty() &&
            !slow.AcceptDropFiles({src}, 0), std::to_wstring(elapsed));
      slow.Destroy();
      postBarrier->store(2);
      const double drain = NowMs();
      while (postBarrier.use_count() > 1 && NowMs() - drain < 3000) Sleep(5);
      gate.Check(L"P2 窗口销毁后迟到结果自行清理", postBarrier.use_count() == 1 && noStaging() &&
            ReadContent(src) == "ORIGINAL" && !Exists(ownedRoot + L"\\stalled.txt"));
    }
  }

  {
    FolderWindow copying;
    const bool created = copying.Create(hInst, 440, 340);
    gate.Check(L"P2 取消夹具窗口已创建", created);
    if (created) {
      Quiesce(&copying);
      copying.SetModel({}, ownedRoot);
      const std::string content(1024 * 1024, 'C');
      const auto src = MakeFile(sandbox + L"\\src\\cancel.txt", content);
      const auto queued = MakeFile(sandbox + L"\\src\\queued.txt", "Q");
      auto entered = std::make_shared<std::atomic_bool>(false);
      copying.DropProgressForTest([entered](const std::atomic_bool& cancelled) {
        entered->store(true);
        const auto limit = GetTickCount64() + 3000;
        while (!cancelled && GetTickCount64() < limit) Sleep(5);
      });
      const bool started = copying.AcceptDropFiles({src, queued}, 0);
      const double start = NowMs();
      while (started && !entered->load() && NowMs() - start < 3000) Sleep(5);
      copying.FinishDropCopies(GetTickCount64());
      HANDLE original = CreateFileW(src.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      std::string bytes(content.size() + 1, 0);
      DWORD read = 0;
      const bool intact = original != INVALID_HANDLE_VALUE &&
          ReadFile(original, bytes.data(), (DWORD)bytes.size(), &read, nullptr) &&
          read == content.size() && bytes.compare(0, read, content) == 0;
      if (original != INVALID_HANDLE_VALUE) CloseHandle(original);
      gate.Check(L"P2 复制回调取消后无部分文件且跳过后续任务", started && entered->load() &&
            copying.model().empty() && noStaging() && !Exists(ownedRoot + L"\\cancel.txt") &&
            !Exists(ownedRoot + L"\\queued.txt") && intact &&
            ReadContent(queued) == "Q");
      copying.Destroy();
    }
  }

  // N-04：两个成功的复制之间夹一个失败项。不派发后续消息，按产品顺序收尾并保存。
  {
    w.SetModel({}, ownedRoot);
    const auto first = MakeFile(sandbox + L"\\src\\exit-1.txt", "ONE");
    const auto second = MakeFile(sandbox + L"\\src\\exit-2.txt", "TWO");
    const auto blocked = MakeFile(sandbox + L"\\src\\exit-blocked.txt", "BLOCKED");
    HANDLE lock = CreateFileW(blocked.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    const bool accepted = w.AcceptDropFiles({first, blocked, second}, 0);
    w.FinishDropCopies();
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    const std::vector<std::wstring> expected{ownedRoot + L"\\exit-1.txt", ownedRoot + L"\\exit-2.txt"};
    std::vector<std::wstring> disk;
    gate.Check(L"N-04 退出前收齐成功副本并清除失败占位", lock != INVALID_HANDLE_VALUE && accepted &&
          Paths(w.model()) == expected && ReadContent(expected[0]) == "ONE" &&
          ReadContent(expected[1]) == "TWO" && ReadPersistedOrder(store, &disk) && disk == expected);
    const bool saved = store.SaveAtomic(&werr);
    w.Destroy();
    gate.Check(L"N-04 移走源文件后重读配置，仍引用两份副本",
          saved && DeleteFileW(first.c_str()) && DeleteFileW(second.c_str()) &&
          ReadPersistedOrder(store, &disk) && disk == expected && Exists(disk[0]) && Exists(disk[1]));
  }
}
}  // namespace mf::probe::b5tests
