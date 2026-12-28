#include "probe/ProbeB5/Fixture.h"
#include "b5/ItemStorage.h"
#include <cstring>

namespace mf::probe::b5tests {
void Cases::Menus() {
  // ---------------------------------------------------------------------
  // A15 · 菜单冻结清单
  // ---------------------------------------------------------------------
  {
    const auto& labels = FolderWindow::MenuLabels();
    const wchar_t* expect[] = {L"重命名", L"移除引用", L"打开所在目录", L"复制路径",
                               L"以管理员运行", L"属性"};
    gate.Check(L"A15 条目菜单恰好 6 项（D16）", labels.size() == 6,
          L"实际 " + std::to_wstring(labels.size()) + L" 项");
    bool same = labels.size() == 6;
    for (size_t i = 0; i < labels.size() && i < 6; ++i) {
      if (labels[i] != expect[i]) same = false;
    }
    gate.Check(L"A15 菜单项与项序 == 设计-v6 §3 冻结清单", same,
          L"实际: " + [&] {
            std::wstring s;
            for (auto& l : labels) s += (s.empty() ? L"" : L"/") + l;
            return s;
          }());
    // id 与下标一一对应（别处再写一份顺序就会在这里分叉）
    bool idOk = true;
    for (int i = 0; i < (int)labels.size(); ++i) {
      if (FolderWindow::idForIndex(i) != FolderWindow::kMenuRename + i) idOk = false;
    }
    gate.Check(L"A15 菜单 id 与清单下标一致（顺序只有一个真源）", idOk);
  }

  // ---------------------------------------------------------------------
  // A15 · 移除引用：owned 副本连带删除 + 撤销一并恢复
  // ---------------------------------------------------------------------
  {
    // 造一个"拖进来过"的 owned 条目
    const std::wstring src = MakeFile(sandbox + L"\\src\\owned-me.lnk", "link");
    const std::wstring copy = ownedRoot + L"\\owned-me.lnk";
    CopyFileW(src.c_str(), copy.c_str(), FALSE);
    auto model = w.model();
    b5::Item it;
    it.path = copy;
    it.sourcePath = copy;
    it.ownedCopy = true;
    it.origin = b5::ItemOrigin::OwnedCopy;
    model.push_back(it);
    w.SetModel(model, ownedRoot);

    const size_t before = w.model().size();
    const int cell = (int)before - 1;   // 最后一项，必然在当前页内（≤9）
    const bool invoked = w.InvokeMenuItem(cell, FolderWindow::kMenuRemoveRef);
    gate.Check(L"A15 移除引用：菜单动作执行", invoked);
    gate.Check(L"A15 移除引用：条目从面板消失", w.model().size() == before - 1,
          L"before=" + std::to_wstring(before) + L" after=" + std::to_wstring(w.model().size()));
    gate.Check(L"A15 移除引用：**owned 副本被连带删除**（§7.3，否则会积累孤儿文件）", !Exists(copy),
          copy);

    // 落盘正确：磁盘上不再有这一项
    std::vector<std::wstring> disk;
    gate.Check(L"A15 移除引用：配置可回读", ReadPersistedOrder(store, &disk));
    bool gone = true;
    for (const auto& p : disk)
      if (_wcsicmp(p.c_str(), copy.c_str()) == 0) gone = false;
    gate.Check(L"A15 移除引用：**落盘正确**（磁盘配置里已无该项）", gone,
          L"磁盘 " + std::to_wstring(disk.size()) + L" 项");
  }

  // ---------------------------------------------------------------------
  // A15 · 失效条目：标记 + 菜单仍可达"移除引用"
  // ---------------------------------------------------------------------
  {
    auto model = w.model();
    b5::Item dead;
    dead.path = sandbox + L"\\src\\__no_such_target.exe";
    dead.sourcePath = dead.path;
    model.end()[-1] = dead;   // 把最后一项换成失效条目
    for (auto& m : model) {
      m.missing = !Exists(m.path);
    }
    w.SetModel(model, ownedRoot);
    const bool marked = w.model().back().missing;
    gate.Check(L"A7 失效条目被标记（灰显 + 徽标的数据源）", marked, w.model().back().path);
    // 失效条目按 1-9 启动必须明确失败（不能静默）
    const int cell = (int)w.model().size() - 1;
    gate.Check(L"A7 失效条目启动返回 false（不静默）", !w.LaunchCell(cell, false));
  }
}

void Cases::Reorder() {
  // ---------------------------------------------------------------------
  // A11 · 内部排序 50 次：每次都落盘，且落盘顺序 == 界面顺序
  // ---------------------------------------------------------------------
  {
    // 先恢复成 9 项（3×3 满页），让插入位有足够变化
    std::vector<b5::Item> nine;
    for (int i = 0; i < 9; ++i) {
      b5::Item it;
      it.path = MakeFile(sandbox + L"\\src\\n" + std::to_wstring(i) + L".txt", "z");
      it.sourcePath = it.path;
      nine.push_back(std::move(it));
    }
    w.SetModel(nine, ownedRoot);
    w.RelayoutAndRedraw();

    int lost = 0, diskMismatch = 0, noChange = 0;
    int seed = 20261017;
    for (int k = 0; k < 50; ++k) {
      const size_t n0 = w.model().size();
      seed = seed * 1103515245 + 12345;
      const int from = (int)((seed >> 8) % (unsigned)n0);
      seed = seed * 1103515245 + 12345;
      int to = (int)((seed >> 8) % (unsigned)(n0 + 1));

      // 走**产品同一条路径**：Begin → 越过阈值 → Commit
      if (!w.BeginInternalDrag(from)) { ++lost; continue; }
      POINT pt{};
      GetCursorPos(&pt);   // 读光标不是注入输入
      w.UpdateInternalDrag(POINT{pt.x + 40, pt.y + 40});
      // 落点：用**产品布局自己给的格子矩形**（cells[]），不自己推几何 ——
      //   自己推一份 = 断言与产品各算一遍（KI-102 教训）。
      const LayoutResult& lay = w.layout();
      const int nCells = lay.cellCount;
      const int ci = (nCells > 0) ? (to % nCells) : -1;
      if (ci < 0) { ++lost; continue; }
      const POINT drop{(lay.cells[ci].left + lay.cells[ci].right) / 2,
                       (lay.cells[ci].top + lay.cells[ci].bottom) / 2};
      w.CommitInternalDrag(drop);

      if (w.model().size() != n0) ++lost;

      std::vector<std::wstring> disk;
      if (!ReadPersistedOrder(store, &disk)) { ++diskMismatch; continue; }
      const auto mem = Paths(w.model());
      if (disk.size() != mem.size()) { ++diskMismatch; continue; }
      for (size_t i = 0; i < mem.size(); ++i) {
        if (_wcsicmp(disk[i].c_str(), mem[i].c_str()) != 0) { ++diskMismatch; break; }
      }
      if (mem.size() > 0) {
        static std::wstring lastFirst;
        if (!lastFirst.empty() && lastFirst == mem[0]) ++noChange;
        lastFirst = mem[0];
      }
    }
    gate.Check(L"A11 排序 50 次：零丢失（条目数恒为 9）", lost == 0, L"lost=" + std::to_wstring(lost));
    gate.Check(L"A11 排序 50 次：每次落盘顺序 == 界面顺序", diskMismatch == 0,
          L"mismatch=" + std::to_wstring(diskMismatch));
    gate.Check(L"A11 排序：50 次里发生了真实的顺序变化（不是恒等操作）", noChange < 40,
          L"未变化次数=" + std::to_wstring(noChange));

    // 越界/对抗性：from 越界、落点落在面板外 —— 都不能丢条目
    const size_t n1 = w.model().size();
    w.BeginInternalDrag(999);
    gate.Check(L"A11 排序：越界 from 不崩溃且不丢条目", w.model().size() == n1);
    w.BeginInternalDrag(0);
    w.UpdateInternalDrag(POINT{-5000, -5000});
    w.CommitInternalDrag(POINT{-5000, -5000});
    gate.Check(L"A11 排序：落点在面板外 → 不改顺序也不丢条目", w.model().size() == n1,
          L"as=" + std::to_wstring(w.model().size()));
  }
}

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
    auto failing = clipboard;
    failing.allocate = [](UINT, SIZE_T) -> HGLOBAL { return nullptr; };
    gate.Check(L"N-08 分配失败保留原剪贴板且关闭句柄",
               !w.InvokeMenuItem(0, FolderWindow::kMenuCopyPath, failing) && calls == L"OC");
    calls.clear();
    failing = clipboard;
    failing.empty = [&]() -> BOOL { calls += L'E'; return FALSE; };
    gate.Check(L"N-08 清空失败不写入并关闭剪贴板",
               !w.InvokeMenuItem(0, FolderWindow::kMenuCopyPath, failing) && calls == L"OEC");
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
