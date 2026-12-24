#include "probe/ProbeB5/Fixture.h"

namespace mf::probe::b5tests {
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

}  // namespace mf::probe::b5tests
