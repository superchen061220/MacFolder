#include "probe/ProbeB5/Fixture.h"

namespace mf::probe::b5tests {
void Cases::Undo() {
  // ---- 用例 1：正常还原（连续 ≥3 次破坏性操作 → 逐步还原）----
  //   A14 原文："连续 ≥3 次破坏性操作（移除引用/移动/重命名）后 Ctrl+Z 逐步还原且落盘正确"
  {
    std::vector<b5::Item> init;
    const wchar_t* names[] = {L"a.lnk", L"b.lnk", L"c.lnk", L"d.lnk", L"e.lnk"};
    for (int i = 0; i < 5; ++i) {
      b5::Item it;
      it.path = ownedRoot + L"\\" + names[i];
      MakeFile(it.path, "content-of-" + std::to_string(i));
      it.sourcePath = it.path;
      it.ownedCopy = true;
      init.push_back(std::move(it));
    }
    w.SetModel(init, ownedRoot);
    w.SetGrid(GridSpec{3, 3});
    w.SetExpanded(true);
    w.RelayoutAndRedraw();
    w.undoStackClearForTest();

    const auto order0 = JoinLeaves(w.model());

    // ① 重命名第 0 项
    w.InvokeMenuItem(0, FolderWindow::kMenuRename);
    // ② 移除引用第 1 项（连带删 owned 副本）
    const std::wstring removedPath = w.model()[1].path;
    w.InvokeMenuItem(1, FolderWindow::kMenuRemoveRef);
    // ③ 再重命名第 0 项
    w.InvokeMenuItem(0, FolderWindow::kMenuRename);

    const size_t depth = w.undoDepth();
    gate.Check(L"A14 前置：3 次破坏性操作都进了撤销栈", depth == 3,
          L"depth=" + std::to_wstring(depth));
    const auto orderAfterOps = JoinLeaves(w.model());
    gate.Check(L"A14 三次操作后状态确实变了", orderAfterOps != order0,
          L"now=" + orderAfterOps);

    // 逐步还原：每次只退一步
    const bool u1 = w.Undo();
    const size_t d1 = w.undoDepth();
    const bool u2 = w.Undo();
    const size_t d2 = w.undoDepth();
    const bool u3 = w.Undo();
    const size_t d3 = w.undoDepth();
    gate.Check(L"A14 撤销 1/3 成功且只退一步", u1 && d1 == 2, L"depth=" + std::to_wstring(d1));
    gate.Check(L"A14 撤销 2/3 成功且只退一步", u2 && d2 == 1, L"depth=" + std::to_wstring(d2));
    gate.Check(L"A14 撤销 3/3 成功且栈清空", u3 && d3 == 0, L"depth=" + std::to_wstring(d3));
    gate.Check(L"A14 三步还原后条目表回到操作前", JoinLeaves(w.model()) == order0,
          L"now=" + JoinLeaves(w.model()) + L"  want=" + order0);
    gate.Check(L"A14 还原后 owned 副本文件回来了（移除引用连带的删除被撤销）", Exists(removedPath),
          removedPath);
    std::vector<std::wstring> disk;
    ReadPersistedOrder(store, &disk);
    bool diskOk = disk.size() == w.model().size();
    if (diskOk) {
      for (size_t i = 0; i < disk.size(); ++i)
        if (_wcsicmp(disk[i].c_str(), w.model()[i].path.c_str()) != 0) diskOk = false;
    }
    gate.Check(L"A14 还原后**落盘正确**（磁盘 == 界面）", diskOk,
          L"disk=" + std::to_wstring(disk.size()) + L" ui=" + std::to_wstring(w.model().size()));
    gate.Check(L"A14 栈空后再撤销 → 明确返回 false（不崩溃、不静默）", !w.Undo());
  }

  // ---- 用例 2：目标已删还原（§7.9.1 第 2 条）----
  //   "拖出后用户又删了那个文件再按 Ctrl+Z，还原正确 = **只还原面板引用**并明说"
  //   这里用 b5 的纯逻辑 + 产品 Undo 路径共同验（真 DoDragDrop 会在无人值守时接管鼠标，故不发起）
  {
    const std::wstring dest = sandbox + L"\\src\\dragged-out.lnk";
    MakeFile(dest, "moved");
    // 构造"拖出(move)且条目同步移除"的记录，写进产品同一条撤销路径
    std::vector<b5::Item> cur = w.model();
    b5::Item moved;
    moved.path = ownedRoot + L"\\moved.lnk";
    MakeFile(moved.path, "orig");
    moved.ownedCopy = true;
    cur.push_back(moved);
    w.SetModel(cur, ownedRoot);
    w.undoStackClearForTest();
    const size_t before = w.model().size();

    // 模拟产品在 move 分支里做的事：删除条目 + 压栈
    w.simulateDragOutMoveForTest((int)before - 1, dest);

    // 用户删掉了目标文件
    DeleteFileW(dest.c_str());
    gate.Check(L"A14 边界②：前置 —— 目标文件确实已被用户删掉", !Exists(dest));

    const bool undone = w.Undo();
    gate.Check(L"A14 边界②（目标已删）：撤销成功", undone);
    gate.Check(L"A14 边界②：**只还原面板引用**（条目回来了）", w.model().size() == before,
          L"size=" + std::to_wstring(w.model().size()));
    gate.Check(L"A14 边界②：提示里**明说**「原目标已不在」",
          w.lastUndoMessage().find(L"已不在") != std::wstring::npos, w.lastUndoMessage());
    gate.Check(L"A14 边界②：不谎称文件已恢复（自己不重建一个假目标）", !Exists(dest));
  }

  // ---- 用例 3：目标仍存在还原（按 effect 反做）----
  {
    const std::wstring dest = sandbox + L"\\src\\still-there.lnk";
    MakeFile(dest, "copy");
    w.undoStackClearForTest();
    const size_t n0 = w.model().size();
    // copy 语义：条目不动；撤销 = 删掉目标那一份
    w.simulateDragOutCopyForTest(0, dest);
    gate.Check(L"A14 边界③：前置 —— 目标文件存在", Exists(dest));
    const bool undone = w.Undo();
    gate.Check(L"A14 边界③（目标仍在，copy）：撤销成功", undone);
    gate.Check(L"A14 边界③：按 effect 反做 —— 删掉拖出去的那一份", !Exists(dest));
    gate.Check(L"A14 边界③：copy 撤销**不动条目**（条目数不变）", w.model().size() == n0,
          L"size=" + std::to_wstring(w.model().size()));
  }

  // ---- 用例 4：排序撤销（A11 与 A14 的交界）----
  {
    std::vector<b5::Item> init;
    for (int i = 0; i < 4; ++i) {
      b5::Item it;
      it.path = ownedRoot + L"\\s" + std::to_wstring(i) + L".lnk";
      MakeFile(it.path, "s");
      it.ownedCopy = true;
      init.push_back(std::move(it));
    }
    w.SetModel(init, ownedRoot);
    w.RelayoutAndRedraw();
    w.undoStackClearForTest();
    const auto before = JoinLeaves(w.model());

    w.BeginInternalDrag(0);
    POINT pt{};
    GetCursorPos(&pt);
    w.UpdateInternalDrag(POINT{pt.x + 40, pt.y + 40});
    const LayoutResult& lay = w.layout();
    const POINT dropPt = lay.cellCount > 2
                             ? POINT{(lay.cells[2].left + lay.cells[2].right) / 2,
                                     (lay.cells[2].top + lay.cells[2].bottom) / 2}
                             : POINT{-1, -1};
    w.CommitInternalDrag(dropPt);
    const auto afterMove = JoinLeaves(w.model());
    gate.Check(L"A14 排序撤销：前置 —— 顺序确实变了", afterMove != before,
          L"after=" + afterMove);
    w.Undo();
    gate.Check(L"A14 排序撤销：顺序逐项回到操作前", JoinLeaves(w.model()) == before,
          L"now=" + JoinLeaves(w.model()) + L" want=" + before);
    std::vector<std::wstring> disk;
    ReadPersistedOrder(store, &disk);
    bool diskOk = disk.size() == w.model().size();
    if (diskOk)
      for (size_t i = 0; i < disk.size(); ++i)
        if (_wcsicmp(disk[i].c_str(), w.model()[i].path.c_str()) != 0) diskOk = false;
    gate.Check(L"A14 排序撤销后落盘正确", diskOk);
  }

  // ---- 用例 5：备份也丢了（P2-C）----
  //   "移除引用"会先建同目录备份再删副本。若备份后来被外部清掉（清理工具、用户手删），
  //   恢复必然失败。旧写法在这里整体 return：条目消失、文件也没回来，而日志写着
  //   "条目仍会还原"—— 承诺与行为相反。期望：降级为 PlanRemoveUndo 的 NeedFile 语义，
  //   条目照常回到面板，提示如实说"请重新拖入"。
  {
    std::vector<b5::Item> init;
    b5::Item it;
    it.path = ownedRoot + L"\\backup-gone.lnk";
    MakeFile(it.path, "vital");
    it.sourcePath = it.path;
    it.ownedCopy = true;
    init.push_back(std::move(it));
    w.SetModel(init, ownedRoot);
    w.SetGrid(GridSpec{3, 3});
    w.RelayoutAndRedraw();
    w.undoStackClearForTest();
    const size_t before = w.model().size();

    w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    const std::wstring bak = w.topRemoveBackupForTest();
    gate.Check(L"P2-C 前置：移除引用建立了 owned 备份", !bak.empty(), bak);
    gate.Check(L"P2-C 前置：条目已从面板移除", w.model().size() + 1 == before,
          L"size=" + std::to_wstring(w.model().size()));
    if (!bak.empty()) DeleteFileW(bak.c_str());   // 模拟备份被外部清掉
    gate.Check(L"P2-C 前置：备份文件确实已不存在", bak.empty() || !Exists(bak), bak);

    const bool ok = w.Undo();
    gate.Check(L"P2-C 备份丢失时撤销仍成功（不整体放弃）", ok);
    gate.Check(L"P2-C 条目**照常还原**回面板", w.model().size() == before,
          L"size=" + std::to_wstring(w.model().size()));
    gate.Check(L"P2-C 提示如实说明「需重新拖入」",
          w.lastUndoMessage().find(L"重新拖入") != std::wstring::npos, w.lastUndoMessage());
  }

  // ---- 用例 6：原路径被新拖入的同名文件占用（X-04，2026-12-21）----
  //   移除 owned 条目后，同名新文件合法地占用已空出的 owned 路径；此时撤销必须拒绝把旧条目
  //   还原成"指向新文件的健康条目"。旧副本仍在隐藏备份里，撤销记录保留；移走占用文件后重试
  //   必须成功恢复旧内容。
  {
    const std::wstring originalPath = ownedRoot + L"\\taken-name.lnk";
    MakeFile(originalPath, "OLD-CONTENT");
    std::vector<b5::Item> init;
    b5::Item it;
    it.path = originalPath;
    it.sourcePath = originalPath;
    it.ownedCopy = true;
    init.push_back(std::move(it));
    w.SetModel(init, ownedRoot);
    w.SetGrid(GridSpec{3, 3});
    w.RelayoutAndRedraw();
    w.undoStackClearForTest();

    w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    const std::wstring bak = w.topRemoveBackupForTest();
    gate.Check(L"X-04 前置：移除引用建立备份并移出条目",
          !bak.empty() && Exists(bak) && w.model().empty(),
          L"bak=" + bak + L" size=" + std::to_wstring(w.model().size()));
    // 新拖入的同名文件合法地占用已空出的 owned 路径
    MakeFile(originalPath, "NEW-CONTENT");
    const std::string occupiedContent = ReadContent(originalPath);
    const bool refused = !w.Undo();
    gate.Check(L"X-04 原路径被新文件占用 ⇒ 撤销拒绝恢复旧条目（不产生指向新文件的健康条目）",
          refused && w.model().empty(),
          L"undo=" + std::wstring(refused ? L"false" : L"true") +
              L" size=" + std::to_wstring(w.model().size()));
    gate.Check(L"X-04 撤销记录保留、可重试（不弹栈）", w.undoDepth() == 1,
          L"depth=" + std::to_wstring(w.undoDepth()));
    gate.Check(L"X-04 旧副本仍在备份、占用路径的新文件未被覆盖",
          Exists(bak) && Exists(originalPath) && occupiedContent == "NEW-CONTENT",
          L"bakExists=" + std::to_wstring(Exists(bak) ? 1 : 0) + L" newContent=" +
              std::wstring(occupiedContent.begin(), occupiedContent.end()));

    // 移走占用文件后重试：旧条目与旧内容恢复，备份被消费
    DeleteFileW(originalPath.c_str());
    const bool retried = w.Undo();
    gate.Check(L"X-04 移走占用文件后重试撤销成功并恢复旧条目",
          retried && w.model().size() == 1 && w.model()[0].path == originalPath &&
              !w.model()[0].missing,
          L"undo=" + std::to_wstring(retried ? 1 : 0) + L" size=" +
              std::to_wstring(w.model().size()));
    const std::string restoredContent = ReadContent(originalPath);
    gate.Check(L"X-04 恢复的是旧内容（OLD-CONTENT）", restoredContent == "OLD-CONTENT",
          L"content=" + std::wstring(restoredContent.begin(), restoredContent.end()));
    gate.Check(L"X-04 重试成功后备份已被消费", !Exists(bak), L"bak=" + bak);
  }
}

}  // namespace mf::probe::b5tests
