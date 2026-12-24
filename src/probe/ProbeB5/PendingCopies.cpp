#include "probe/ProbeB5/Fixture.h"
#include "common/Util.h"

namespace mf::probe::b5tests {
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
