// MacFolder · probe/ProbeB5.cpp
// B5（2026-10-17）验收探针：`--test-drop=<目录>` 与 `--test-undo=<目录>`
//
// 为什么单独一支而不是塞进 ProbeWidget.cpp（那已 4000+ 行）：
//   B5 验的是**数据变更契约**（拖入/排序/菜单/撤销/落盘），与渲染/动画无关；
//   放在一起后每次都要跑一分钟的动画段落才能看到 B5 的一条失败。
//
// 覆盖（逐条对齐批次计划 §B.4 的验收与 §E 的 A 表）：
//   A2  拖入 ≤300ms 且落盘            → Drop 段落：计时 + 落盘比对
//   A11 拖出 + 面板内排序 50 次零丢失  → Reorder 段落：50 次走位 + 每次落盘比对顺序
//   A14 连续 ≥3 次破坏性操作后逐步还原 → Undo 段落：**§7.9.1 三条边界用例各一条**
//   A15 条目菜单 6 项 + 失效清理落盘   → Menu 段落：冻结清单 + 移除引用 + owned 副本
//
// 全部**程序内驱动**：不注入键鼠、不投递真实输入、不动他人窗口（附录 C）。
// 拖入走 b5::DropTarget 的 SimulateDrop（与真实 DragEnter/Drop 同一条实现），
// 拖出在无人值守下不发起真实 DoDragDrop（会接管用户鼠标），改为直接验它在产品里的接线与判据。
//
// 退出码：0 = 全过；2 = 有 FAIL。--test-drop-break / --test-undo-break 为门禁 0 的故意破坏。

#include <windows.h>
#include <ole2.h>
#include <utility>

#include "common/Log.h"
#include "common/Util.h"
#include "b5/DropCopyService.h"
#include "config/ConfigStore.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"
#include "ui/FolderWindow.h"

#include "probe/ProbeB5/Fixture.h"

namespace mf {
// ===========================================================================
// --test-drop
// ===========================================================================
int RunTestDrop(const std::wstring& outDir, bool injectBreak) {
  using namespace probe::b5tests;
  probe::Gate gate(L"b5");
  // ⚠ OLE 拖放要求**单线程套间**，且必须由**产品启动路径**初始化（common/Com.h 的 mf::ComScope）。
  //   探针在这里**故意不自己初始化**：KI-186 的教训正是「探针自己补了 OleInitialize，
  //   于是产品路径缺初始化也门禁全绿」。这里只做一次只读核对 ——
  //   产品已起过 OLE ⇒ 本线程再调 OleInitialize 返回 S_FALSE；若返回 S_OK，
  //   说明产品没起（是探针把它补上的），断言必须报红。
  const HRESULT oleHr = OleInitialize(nullptr);
  const bool oleFromProduct = (oleHr == S_FALSE);
  if (oleHr == S_OK) OleUninitialize();  // 只在我们自己起起来的异常情况下配平
  const std::wstring dir = outDir.empty() ? L"drop-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-drop 开始，输出目录: " + dir);
  gate.table += L"# B5 test-drop 判定表（A2 拖入 / A11 排序 / A15 菜单）\n";
  gate.Check(L"A2 前置：OLE 已由产品启动路径初始化（OleInitialize 应返回 S_FALSE）",
        oleFromProduct, HrText(oleHr));

  const std::wstring sandbox = MakeSandbox(L"drop");
  const std::wstring ownedRoot = sandbox + L"\\owned";
  const std::wstring cfgPath = sandbox + L"\\folders.json";

  // 独立服务测试不创建窗口。通知只负责唤醒，结果由调用者按占位 ID 消费。
  {
    std::atomic_int wakes{0};
    b5::DropCopyService service([&wakes] { ++wakes; });
    const auto src = MakeFile(sandbox + L"\\direct.txt", "DIRECT");
    const auto exe = MakeFile(sandbox + L"\\direct.exe", "REF");
    gate.Check(L"P5 拒绝空批次和不匹配的占位 ID",
          !service.Start({}, {}, ownedRoot) && !service.Start({src}, {}, ownedRoot));
    std::vector<b5::Item> items(2);
    items[0].placeholderId = 42;
    items[1].placeholderId = 41;
    const bool started = service.Start({src, exe}, {41, 42}, ownedRoot);
    const double start = NowMs();
    while (started && service.Pending() < 2 && NowMs() - start < 3000) Sleep(5);
    gate.Check(L"P5 两条结果只唤醒一次，消费前保留占位",
          started && service.Pending() == 2 && wakes == 1 && items[1].placeholderId == 41);
    gate.Check(L"P5 无窗口按 ID 定稿外部引用与副本",
          service.Drain(items, ownedRoot) && items.size() == 2 && items[0].path == exe &&
          !items[0].ownedCopy && items[1].ownedCopy && ReadContent(items[1].path) == "DIRECT");
    gate.Check(L"P5 已消费结果不重复应用，关闭后不接收任务",
          !service.Drain(items, ownedRoot) && !service.Finish(GetTickCount64() + 1500, items, ownedRoot) &&
          !service.Start({src}, {43}, ownedRoot) && service.Pending() == 0);
  }

  // ---- 配置 + 窗口 ----
  ConfigStore store;
  store.path = cfgPath;
  // B6：配置顶层变成 AppConfig ⇒ 条目挂在 folders[0] 上（这里固定只用一个文件夹）
  store.EnsurePrimaryFolder().id = L"g-01";
  FolderWindow w;
  const HINSTANCE hInst = GetModuleHandleW(nullptr);
  if (!w.Create(hInst, 400, 300)) {
    gate.Check(L"挂件窗口创建", false, L"Create 返回 false");
    return 2;
  }
  Quiesce(&w);

  // 落盘钩子：与产品 main.cpp 同一条路径（model → ToConfig → SaveAtomic）
  std::wstring werr;
  w.SetPersistHook([&store] { return &store.EnsurePrimaryFolder(); },
                   [&store, &werr] { return store.SaveAtomic(&werr); });

  // 初始 5 项（都是真实存在的文件，避免"失效条目"混淆 A11 的判定）
  std::vector<b5::Item> init;
  for (int i = 0; i < 5; ++i) {
    b5::Item it;
    it.path = MakeFile(sandbox + L"\\src\\i" + std::to_wstring(i) + L".txt", "0123456789");
    it.sourcePath = it.path;
    init.push_back(std::move(it));
  }
  w.SetModel(init, ownedRoot);
  w.SetGrid(GridSpec{3, 3});
  w.SetExpanded(true);
  w.RelayoutAndRedraw();

  probe::b5tests::Cases suite{gate, w, store, sandbox, ownedRoot, hInst, werr};
  suite.Menus();
  suite.Reorder();
  suite.DropCopy();
  suite.Isolation();
  suite.Completion(init);
  suite.PendingCopies(init);

  // ---------------------------------------------------------------------
  // 负向自证（门禁 0 的"这个夹具会红吗"由 --test-drop-break 负责；
  //   这里只做一次进程内自证：故意用错期望值必须被判红）
  // ---------------------------------------------------------------------
  {
    std::vector<std::wstring> disk;
    ReadPersistedOrder(store, &disk);
    // 负向自证的**口径**（第一版写歪了：把"依赖注入的破坏"当成了"夹具是否可信"）：
    //   · 正常模式：期望值取**正确**的（disk.size()），这条必须绿；
    //   · break 模式（--test-drop-break）：期望值故意取错的（+1），这条必须红 ——
    //     门禁 0 就是靠它证明"这套判定表真的会红"，而不是永远绿。
    const size_t wrongExpect = injectBreak ? disk.size() + 1 : disk.size();
    const bool caught = (disk.size() == wrongExpect);
    gate.Check(injectBreak ? L"[破坏] 故意错的期望值（磁盘条目数 = 实际+1）"
                      : L"[自证] 正确期望值（磁盘条目数 == 实际）",
          caught, L"负向用例");
    if (!injectBreak) {
      gate.Check(L"负向自证：正确期望值确实被判绿（对照 break 模式会红）", caught,
            caught ? L"已报绿" : L"控制组自己红了（夹具不可信！）");
    }
  }

  gate.table += L"checks=" + std::to_wstring(gate.checks) + L" fail=" + std::to_wstring(gate.bad) + L"\n";
  // 报告写不出来 = 证据缺失，本身就算一条失败（不能"跑完就算数"）
  if (!gate.Write(dir, L"b5-drop-report.txt", gate.table)) ++gate.bad;
  Log::Info(L"test-drop 完成 checks=" + std::to_wstring(gate.checks) + L" fail=" + std::to_wstring(gate.bad));
  return gate.bad == 0 ? 0 : 2;
}

// ===========================================================================
// --test-undo（A14）
// ===========================================================================
int RunTestUndo(const std::wstring& outDir, bool injectBreak) {
  using namespace probe::b5tests;
  probe::Gate gate(L"b5");
  const std::wstring dir = outDir.empty() ? L"undo-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-undo 开始，输出目录: " + dir);
  gate.table += L"# B5 test-undo 判定表（A14 / 设计-v6 §7.9.1 三条边界用例）\n";

  const std::wstring sandbox = MakeSandbox(L"undo");
  const std::wstring ownedRoot = sandbox + L"\\owned";
  ConfigStore store;
  store.path = sandbox + L"\\folders.json";

  FolderWindow w;
  const HINSTANCE hInst = GetModuleHandleW(nullptr);
  if (!w.Create(hInst, 420, 320)) {
    gate.Check(L"挂件窗口创建", false, L"Create 返回 false");
    return 2;
  }
  Quiesce(&w);
  std::wstring werr;
  w.SetPersistHook([&store] { return &store.EnsurePrimaryFolder(); },
                   [&store, &werr] { return store.SaveAtomic(&werr); });

  probe::b5tests::Cases suite{gate, w, store, sandbox, ownedRoot, hInst, werr};
  suite.Undo();
  suite.ClipboardAndStorage();
  suite.UndoFailures();

  // ---- 负向自证 ----
  {
    // 与 --test-drop 同一口径：正常模式用**正确**期望值（必须绿），break 模式故意用错的（必须红）
    const size_t expectDepth = injectBreak ? 99 : w.undoDepth();
    const bool caught = (w.undoDepth() == expectDepth);
    gate.Check(injectBreak ? L"[破坏] 故意错的期望值（undoDepth == 99）"
                      : L"[自证] 正确期望值（undoDepth 与自身一致）",
          caught, L"depth=" + std::to_wstring(w.undoDepth()));
    if (!injectBreak) {
      gate.Check(L"负向自证：控制组该项必须为绿（break 模式下同一判据会红）", caught,
            caught ? L"已报绿" : L"控制组自己红了（夹具不可信！）");
    }
  }

  gate.table += L"checks=" + std::to_wstring(gate.checks) + L" fail=" + std::to_wstring(gate.bad) + L"\n";
  if (!gate.Write(dir, L"b5-undo-report.txt", gate.table)) ++gate.bad;
  Log::Info(L"test-undo 完成 checks=" + std::to_wstring(gate.checks) + L" fail=" + std::to_wstring(gate.bad));
  return gate.bad == 0 ? 0 : 2;
}

}  // namespace mf
