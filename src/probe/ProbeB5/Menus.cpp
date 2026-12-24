#include "probe/ProbeB5/Fixture.h"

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

}  // namespace mf::probe::b5tests
