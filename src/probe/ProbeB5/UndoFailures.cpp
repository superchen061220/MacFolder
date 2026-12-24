#include "probe/ProbeB5/Fixture.h"

namespace mf::probe::b5tests {
void Cases::UndoFailures() {
  // N-02：拒绝替换真实的临时配置文件。移除失败不能污染内存配置或覆盖已有撤销记录。
  {
    b5::Item it;
    it.path = it.sourcePath = ownedRoot + L"\\locked-save.txt";
    it.ownedCopy = true;
    MakeFile(it.path, "KEEP");
    w.SetModel({it}, ownedRoot);
    w.undoStackClearForTest();
    w.SortModel(true);  // 建立已落盘的基线和一条旧记录
    const size_t depth = w.undoDepth();
    HANDLE lock = CreateFileW(store.path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    gate.Check(L"N-02 前置：已锁定配置，且栈中有旧记录", lock != INVALID_HANDLE_VALUE && depth == 1);
    gate.Check(L"P1 保存失败拒绝重命名", !w.InvokeMenuItem(0, FolderWindow::kMenuRename) &&
          w.model()[0].display == it.display && w.undoDepth() == depth);
    gate.Check(L"P1 保存失败拒绝排序", !w.InvokePanelMenuItem(FolderWindow::kPanelMenuSortByName) &&
          w.undoDepth() == depth);
    gate.Check(L"P1 保存失败撤销可重试", !w.Undo() && w.undoDepth() == depth);
    const bool removed = w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    gate.Check(L"N-02 移除失败，原条目与副本不变", !removed && w.model().size() == 1 &&
          w.model()[0].path == it.path && ReadContent(it.path) == "KEEP");
    gate.Check(L"N-02 旧撤销记录保留，未新增移除记录",
          w.undoDepth() == depth && w.topRemoveBackupForTest().empty());
    std::vector<std::wstring> disk;
    const std::vector<std::wstring> expected{it.path};
    gate.Check(L"N-02 磁盘配置未变", ReadPersistedOrder(store, &disk) && disk == expected);
    gate.Check(L"N-02 后续保存不会补写失败的移除",
          store.SaveAtomic(&werr) && ReadPersistedOrder(store, &disk) && disk == expected);
    gate.Check(L"N-02 解锁后可正常移除", w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef) &&
          w.model().empty() && !Exists(it.path) && w.undoDepth() == depth + 1 &&
          ReadPersistedOrder(store, &disk) && disk.empty());
    lock = CreateFileW(store.path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool restored = w.Undo();
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    gate.Check(L"P1 文件已恢复但未保存时报告失败且不重复移动", lock != INVALID_HANDLE_VALUE &&
          !restored && w.undoDepth() == depth && ReadContent(it.path) == "KEEP" &&
          w.model().size() == 1 && ReadPersistedOrder(store, &disk) && disk.empty());
    gate.Check(L"P1 下次保存写回恢复结果", store.SaveAtomic() &&
          ReadPersistedOrder(store, &disk) && disk == expected);
  }

  // N-01：不共享 DELETE，令同卷改名失败。备份仍在，必须允许再次撤销。
  {
    b5::Item it;
    it.path = it.sourcePath = ownedRoot + L"\\locked-backup.txt";
    it.ownedCopy = true;
    MakeFile(it.path, "KEEP");
    w.SetModel({it}, ownedRoot);
    w.undoStackClearForTest();
    const size_t depth = w.undoDepth();
    std::vector<std::wstring> disk;
    const std::vector<std::wstring> expected{it.path};
    w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    auto bak = w.topRemoveBackupForTest();
    const auto tryLockedUndo = [&]() {
      HANDLE h = CreateFileW(bak.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h == INVALID_HANDLE_VALUE) return false;
      const bool undone = w.Undo();
      CloseHandle(h);
      return !undone;
    };
    gate.Check(L"N-01 备份占用时拒绝撤销并提示重试",
          tryLockedUndo() && w.lastUndoMessage().find(L"重试") != std::wstring::npos);
    gate.Check(L"N-01 保留记录和备份，条目表与磁盘未变",
          w.model().empty() && w.undoDepth() == depth + 1 && w.topRemoveBackupForTest() == bak &&
          ReadContent(bak) == "KEEP" && ReadPersistedOrder(store, &disk) && disk.empty());
    gate.Check(L"N-01 解锁后重试，恢复原内容并仅弹一条记录",
          w.Undo() && w.undoDepth() == depth && w.model().size() == 1 && !w.model()[0].missing &&
          !Exists(bak) && ReadContent(it.path) == "KEEP" &&
          ReadPersistedOrder(store, &disk) && disk == expected);

    // 再次移除后遇到同样的占用，这次不重试就退出。
    w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    bak = w.topRemoveBackupForTest();
    const bool failed = tryLockedUndo();
    w.Destroy();
    gate.Check(L"N-01 未重试就退出仍保留可恢复的副本", failed && ReadContent(bak) == "KEEP");
    if (!bak.empty()) DeleteFileW(bak.c_str());  // 只清理本用例的沙盒文件
  }
}

}  // namespace mf::probe::b5tests
