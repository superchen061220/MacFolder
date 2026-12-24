#include "probe/ProbeB5/Fixture.h"
#include "common/Util.h"

namespace mf::probe::b5tests {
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
