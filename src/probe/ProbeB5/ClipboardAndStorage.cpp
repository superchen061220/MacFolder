#include "probe/ProbeB5/Fixture.h"
#include <cstring>

namespace mf::probe::b5tests {
void Cases::ClipboardAndStorage() {
  // N-08：系统剪贴板可能含图片、文件或延迟提供的格式。测试只用进程内存，
  // 仍走产品的菜单、分配、Unicode 编码、失败处理和所有权移交路径。
  {
    std::vector<b5::Item> init;
    b5::Item it;
    it.path = ownedRoot + L"\\复制路径-测试.lnk";
    MakeFile(it.path, "copy");
    it.sourcePath = it.path;
    init.push_back(std::move(it));
    w.SetModel(init, ownedRoot);
    w.SetGrid(GridSpec{3, 3});
    w.RelayoutAndRedraw();
    w.undoStackClearForTest();

    bool busy = true;
    bool rejectData = true;
    HANDLE received = nullptr;
    std::wstring calls;
    const FolderWindow::ClipboardOps clipboard{
        [&](HWND owner) -> BOOL {
          calls += L'O';
          return !busy && owner == w.hwnd();
        },
        [&]() -> BOOL { calls += L'E'; return TRUE; },
        [&](UINT format, HANDLE data) -> HANDLE {
          calls += L'S';
          if (rejectData || format != CF_UNICODETEXT) return nullptr;
          received = data;
          return data;
        },
        [&]() -> BOOL { calls += L'C'; return TRUE; }};
    const auto copy = [&] { return w.InvokeMenuItem(0, FolderWindow::kMenuCopyPath, clipboard); };

    const bool copiedWhileBusy = copy();
    gate.Check(L"N-08 剪贴板占用时返回失败，不清空或写入", !copiedWhileBusy && calls == L"O");
    busy = false;
    calls.clear();
    const bool rejected = copy();
    gate.Check(L"N-08 写入失败时返回失败并关闭剪贴板", !rejected && !received && calls == L"OESC");
    rejectData = false;
    calls.clear();
    const bool copied = copy();
    gate.Check(L"N-08 写入成功时移交句柄并关闭剪贴板", copied && received && calls == L"OESC");
    const auto& path = w.model()[0].path;
    const auto bytes = (path.size() + 1) * sizeof(wchar_t);
    bool exact = false;
    if (received) {
      if (const void* data = GlobalLock(received)) {
        exact = GlobalSize(received) >= bytes && std::memcmp(data, path.c_str(), bytes) == 0;
        GlobalUnlock(received);
      }
      GlobalFree(received);
    }
    gate.Check(L"N-08 内存剪贴板收到完整 Unicode 路径及终止符", exact);
  }

  {
    using Failure = b5::ItemStorage::Failure;
    FolderConfig first, second;
    first.hasItems = false;
    FolderConfig* active = &first;
    int saves = 0;
    b5::ItemStorage storage{[&] { return active; }, [&] { ++saves; return false; }};
    b5::Item candidate;
    candidate.path = sandbox + L"\\new.txt";
    gate.Check(L"P5 保存失败精确回滚未初始化的条目表",
          !storage.Commit({candidate}, Failure::Rollback) && !first.hasItems && first.items.empty());
    active = &second;
    gate.Check(L"P5 重新获取配置，待重试结果只写当前文件夹",
          !storage.Commit({candidate}, Failure::RetryLater) && second.hasItems &&
          second.items.size() == 1 && second.items.front().path == candidate.path &&
          first.items.empty() && saves == 2);
    active = nullptr;
    gate.Check(L"P5 目标配置已消失时不调用保存", !storage.Commit({}, Failure::Rollback) && saves == 2);

    b5::UndoBackups backups;
    const auto path = MakeFile(sandbox + L"\\backup-direct.txt", "DIRECT");
    const auto bak = backups.Backup(path);
    const auto occupied = MakeFile(path, "OCCUPIED");
    const auto result = backups.Restore(bak, path);
    backups.Clear();
    gate.Check(L"P5 恢复冲突后清理保留原备份与占用文件",
          result == b5::UndoBackups::RestoreResult::Retry && ReadContent(bak) == "DIRECT" &&
          ReadContent(occupied) == "OCCUPIED");
    const auto abandoned = backups.Backup(occupied);
    backups.Clear();
    gate.Check(L"P5 仅清理本实例未请求恢复的备份",
          !abandoned.empty() && !Exists(abandoned) && ReadContent(bak) == "DIRECT");
  }
}

}  // namespace mf::probe::b5tests
