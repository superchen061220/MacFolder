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
#include <shellapi.h>
#include <shlobj_core.h>
#include <shlwapi.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "b5/ItemModel.h"
#include "b5/OleDrop.h"
#include "b5/UndoStack.h"
#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "config/ConfigStore.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"
#include "shell/IconService.h"
#include "ui/FolderWindow.h"

namespace mf {
namespace {

probe::Gate g_gate(L"b5");
std::wstring& g_table = g_gate.table;
int& g_checks = g_gate.checks;
int& g_bad = g_gate.bad;

void Row(const std::wstring& s) { g_gate.Row(s); }

void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
  g_gate.Check(name, cond, detail);
}

// ⚠ 计时用 mf::NowMs()（common/Util 已有）。**不要**在本文件再定义一个同名函数 ——
//   实测会变成重载歧义 C2668（匿名命名空间里的同名函数与外层 mf::NowMs 同时可见）。

bool WriteReport(const std::wstring& dir, const std::wstring& file, const std::wstring& text) {
  return g_gate.Write(dir, file, text);
}

// 建一个临时测试根目录（**绝不碰用户的 %APPDATA% 真实配置**，见 b5-test-config 的教训）
std::wstring MakeSandbox(const std::wstring& sub) {
  wchar_t tmp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring root = std::wstring(tmp) + L"mf-b5-" + sub;
  // 每次清空重建：残留会让"顺序落盘正确"这类判定变成假绿
  //
  // ⚠⚠ SHFileOperation 的 pFrom 必须是**双空结尾**（路径尾 \0 + 列表结束 \0）。
  //   第一版只 push 了一个 \0 —— 那会让 SHFileOperation 越过字符串末尾继续读，
  //   属于未定义行为（这里必须按文档写死，不能"看起来能跑"就算）。
  //   另外：**只删本探针自己建的那个目录**（名字前缀写死并用绝对路径比对），
  //   任何情况下都不去删别的路径 —— 探针不能有"删错东西"的可能。
  const std::wstring expectPrefix = std::wstring(tmp) + L"mf-b5-";
  if (root.rfind(expectPrefix, 0) == 0 && root.size() > expectPrefix.size()) {
    std::wstring from = root;
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    SHFileOperationW(&op);
  }
  CreateDirectoryW(root.c_str(), nullptr);
  CreateDirectoryW((root + L"\\src").c_str(), nullptr);
  CreateDirectoryW((root + L"\\owned").c_str(), nullptr);
  return root;
}

// 造一个真实的源文件（拖入用它当"用户从桌面拖进来的文件"）
std::wstring MakeFile(const std::wstring& path, const std::string& content = "x") {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::wstring();
  DWORD w = 0;
  WriteFile(h, content.data(), (DWORD)content.size(), &w, nullptr);
  CloseHandle(h);
  return path;
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::string ReadContent(const std::wstring& p) {
  HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::string();
  char buf[256]{};
  DWORD n = 0;
  ReadFile(h, buf, (DWORD)sizeof(buf), &n, nullptr);
  CloseHandle(h);
  return std::string(buf, n);
}

std::vector<std::wstring> Paths(const std::vector<b5::Item>& v) {
  std::vector<std::wstring> o;
  for (const auto& i : v) o.push_back(i.path);
  return o;
}

std::wstring LeafName(const std::wstring& p) {
  const size_t s = p.find_last_of(L"\\/");
  return s == std::wstring::npos ? p : p.substr(s + 1);
}

std::wstring JoinLeaves(const std::vector<b5::Item>& v) {
  std::wstring s;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) s += L",";
    s += LeafName(v[i].path);
  }
  return s;
}

// 从磁盘配置里读回条目顺序（**A11/A15 的"落盘正确"就是比它**）
bool ReadPersistedOrder(const ConfigStore& store, std::vector<std::wstring>* out) {
  ConfigStore re;
  re.path = store.path;
  std::wstring err;
  if (!re.Load(&err)) return false;
  if (out) {
    out->clear();
    if (!re.cfg.folders.empty()) {
      for (const auto& it : re.cfg.folders[0].items) out->push_back(it.path);
    }
  }
  return true;
}

// 关掉动画：B5 的判定与动画无关，开着只会拖慢并引入时序噪声（与 --test-widget 同一纪律）
void Quiesce(FolderWindow* w) {
  w->animatorForTest().SetAnimationsEnabledForTest(false);
}

}  // namespace

// ===========================================================================
// --test-drop
// ===========================================================================
int RunTestDrop(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();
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
  g_table += L"# B5 test-drop 判定表（A2 拖入 / A11 排序 / A15 菜单）\n";
  Check(L"A2 前置：OLE 已由产品启动路径初始化（OleInitialize 应返回 S_FALSE）",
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
    Check(L"P5 拒绝空批次和不匹配的占位 ID",
          !service.Start({}, {}, ownedRoot) && !service.Start({src}, {}, ownedRoot));
    std::vector<b5::Item> items(2);
    items[0].placeholderId = 42;
    items[1].placeholderId = 41;
    const bool started = service.Start({src, exe}, {41, 42}, ownedRoot);
    const double start = NowMs();
    while (started && service.Pending() < 2 && NowMs() - start < 3000) Sleep(5);
    Check(L"P5 两条结果只唤醒一次，消费前保留占位",
          started && service.Pending() == 2 && wakes == 1 && items[1].placeholderId == 41);
    Check(L"P5 无窗口按 ID 定稿外部引用与副本",
          service.Drain(items, ownedRoot) && items.size() == 2 && items[0].path == exe &&
          !items[0].ownedCopy && items[1].ownedCopy && ReadContent(items[1].path) == "DIRECT");
    Check(L"P5 已消费结果不重复应用，关闭后不接收任务",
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
    Check(L"挂件窗口创建", false, L"Create 返回 false");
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

  // ---------------------------------------------------------------------
  // A15 · 菜单冻结清单
  // ---------------------------------------------------------------------
  {
    const auto& labels = FolderWindow::MenuLabels();
    const wchar_t* expect[] = {L"重命名", L"移除引用", L"打开所在目录", L"复制路径",
                               L"以管理员运行", L"属性"};
    Check(L"A15 条目菜单恰好 6 项（D16）", labels.size() == 6,
          L"实际 " + std::to_wstring(labels.size()) + L" 项");
    bool same = labels.size() == 6;
    for (size_t i = 0; i < labels.size() && i < 6; ++i) {
      if (labels[i] != expect[i]) same = false;
    }
    Check(L"A15 菜单项与项序 == 设计-v6 §3 冻结清单", same,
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
    Check(L"A15 菜单 id 与清单下标一致（顺序只有一个真源）", idOk);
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
    Check(L"A15 移除引用：菜单动作执行", invoked);
    Check(L"A15 移除引用：条目从面板消失", w.model().size() == before - 1,
          L"before=" + std::to_wstring(before) + L" after=" + std::to_wstring(w.model().size()));
    Check(L"A15 移除引用：**owned 副本被连带删除**（§7.3，否则会积累孤儿文件）", !Exists(copy),
          copy);

    // 落盘正确：磁盘上不再有这一项
    std::vector<std::wstring> disk;
    Check(L"A15 移除引用：配置可回读", ReadPersistedOrder(store, &disk));
    bool gone = true;
    for (const auto& p : disk)
      if (_wcsicmp(p.c_str(), copy.c_str()) == 0) gone = false;
    Check(L"A15 移除引用：**落盘正确**（磁盘配置里已无该项）", gone,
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
    Check(L"A7 失效条目被标记（灰显 + 徽标的数据源）", marked, w.model().back().path);
    // 失效条目按 1-9 启动必须明确失败（不能静默）
    const int cell = (int)w.model().size() - 1;
    Check(L"A7 失效条目启动返回 false（不静默）", !w.LaunchCell(cell, false));
  }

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
    Check(L"A11 排序 50 次：零丢失（条目数恒为 9）", lost == 0, L"lost=" + std::to_wstring(lost));
    Check(L"A11 排序 50 次：每次落盘顺序 == 界面顺序", diskMismatch == 0,
          L"mismatch=" + std::to_wstring(diskMismatch));
    Check(L"A11 排序：50 次里发生了真实的顺序变化（不是恒等操作）", noChange < 40,
          L"未变化次数=" + std::to_wstring(noChange));

    // 越界/对抗性：from 越界、落点落在面板外 —— 都不能丢条目
    const size_t n1 = w.model().size();
    w.BeginInternalDrag(999);
    Check(L"A11 排序：越界 from 不崩溃且不丢条目", w.model().size() == n1);
    w.BeginInternalDrag(0);
    w.UpdateInternalDrag(POINT{-5000, -5000});
    w.CommitInternalDrag(POINT{-5000, -5000});
    Check(L"A11 排序：落点在面板外 → 不改顺序也不丢条目", w.model().size() == n1,
          L"as=" + std::to_wstring(w.model().size()));
  }

  // ---------------------------------------------------------------------
  // A2 · 拖入：占位条目 ≤300ms + 后台复制 + 落盘
  // ---------------------------------------------------------------------
  {
    // 用 DropTarget 的**真实实现**走一遍（SimulateDrop 内部就是 DragEnter → Drop）
    std::wstring derr;
    const bool registered = w.RegisterDropTarget(&derr);
    Check(L"A2 前置：RegisterDragDrop 成功（分层窗口上也能注册）", registered,
          registered ? L"" : derr);

    // 拖到第 2 格左半边 ⇒ 插入位 1
    // 拖到第 2 个格子的左半边 ⇒ 插入位 1（格矩形取自产品布局的 cells[]）
    const RECT cell = w.layout().cellCount > 1 ? w.layout().cells[1] : RECT{0, 0, 1, 1};
    const POINT dropPt{cell.left + 4, cell.top + 4};

    const std::wstring newFile = MakeFile(sandbox + L"\\src\\dragged.lnk", "LNK-CONTENT");

    // ⚠ 这里刻意不走 b5::DropTarget（它需要真实 IDataObject）；但为了**不另写一份实现**，
    //   我们调用宿主侧的同一个入口 AcceptDropFiles —— 也就是 DropTarget::Drop 真正调的那一个。
    const size_t before = w.model().size();
    const double t0 = NowMs();
    b5::DropTargetInfo infoAtDrop = w.QueryDropTargetInfo(dropPt, false);
    const int ins = b5::InsertionIndexFor(infoAtDrop, false);
    // 期望的插入位由**落点自身**决定：落在第 2 个格子的左半边 ⇒ 插到第 1 项之前。
    //   （第一版拿 `before`（总条目数=9）当期望值，是拿"表有多长"去比"插在哪"—— 判据本身写错了。）
    const bool onCell1 = infoAtDrop.cell == 1;
    const bool accepted = w.AcceptDropFiles({newFile}, ins);
    const double tAccept = NowMs() - t0;

    Check(L"A2 拖入：落点被接受", accepted);
    Check(L"A2 拖入：落点确实被识别为第 2 个条目格", onCell1,
          L"cell=" + std::to_wstring(infoAtDrop.cell) + L" panel=" + std::to_wstring(infoAtDrop.isPanel) +
              L" icon=" + std::to_wstring(infoAtDrop.isIconTile));
    Check(L"A2 拖入：**占位条目在 ≤300ms 内出现**", tAccept <= 300.0,
          L"实际 " + std::to_wstring((int)tAccept) + L"ms（含落判定）");
    Check(L"A2 拖入：占位条目立刻可见（条目数 +1）", w.model().size() == before + 1,
          L"before=" + std::to_wstring(before) + L" after=" + std::to_wstring(w.model().size()));
    // ⚠ 这条断言第一版写成了 `ins >= 0 && ins == before ? true : ins == before` ——
    //   三元表达式两侧其实同一个条件，等于只看 ins == before，真正的"插入位有效"根本没验。
    //   现在拆成两条：插入位必须有效（≥0），且必须等于落点算出来的那个位置。
    Check(L"A2 拖入：插入位有效（落点可判定）", ins >= 0, L"插入位=" + std::to_wstring(ins));
    Check(L"A2 拖入：插入位 == 落点格号（第 2 格左半边 ⇒ 1）", ins == 1,
          L"插入位=" + std::to_wstring(ins) + L" 期望=1");

    // 等后台复制完成（产品里由消息泵驱动；这里直接驱动同一个取样函数）
    const double t1 = NowMs();
    while (w.pendingDropCopies() == 0 && NowMs() - t1 < 5000) {
      Sleep(10);
    }
    w.PumpDropCompletions();

    auto target = [&]() -> const b5::Item* {
      for (const auto& m : w.model())
        if (_wcsicmp(m.sourcePath.c_str(), newFile.c_str()) == 0) return &m;
      return nullptr;
    }();
    Check(L"A2 拖入：复制完成（能找到该条目）", target != nullptr);
    if (target) {
      Check(L"A2 拖入：`.lnk` 被**复制进 owned**（桌面原件保留、不移动）",
            b5::IsUnderRoot(target->path, ownedRoot) && Exists(target->path) && Exists(newFile),
            target->path);
      Check(L"A2 拖入：条目不再处于失效/占位态", !target->missing);
    }
    std::vector<std::wstring> disk;
    Check(L"A2 拖入：落盘可回读", ReadPersistedOrder(store, &disk));
    Check(L"A2 拖入：**落盘正确**（磁盘条目数 == 界面条目数）", disk.size() == w.model().size(),
          L"disk=" + std::to_wstring(disk.size()) + L" ui=" + std::to_wstring(w.model().size()));

    // 对抗性：拖一个不存在的路径 ⇒ 不接受、不留残渣
    const size_t n2 = w.model().size();
    const bool bad = w.AcceptDropFiles({sandbox + L"\\src\\__missing__.lnk"}, 0);
    Check(L"A2 拖入：不存在的路径被拒绝（不产生占位残渣）", !bad && w.model().size() == n2, L"");
    // 文件夹：§7.9 本版忽略（加入子文件夹是 v2），必须**不接受**而不是建一个怪条目
    const std::wstring folder = sandbox + L"\\src\\a-folder";
    CreateDirectoryW(folder.c_str(), nullptr);
    const bool folderAccepted = w.AcceptDropFiles({folder}, 0);
    Check(L"A2 拖入：文件夹按 §7.9 忽略（本版无子文件夹功能）", !folderAccepted &&
              w.model().size() == n2,
          L"");

    // ---- 2026-11-01 修复回归：跨页拖入的插入位必须换算成**全局下标** ----
    //   修前 `AcceptDropFiles` 把 `InsertionIndexFor` 返回的**页内**缝隙号直接当全局下标
    //   ⇒ 第 2 页及以后拖入的文件被插到第 1 页的对应位置。
    {
      const std::vector<b5::Item> savedModel = w.model();
      const int savedPage = w.page();
      std::vector<b5::Item> many;
      for (int i = 0; i < 12; ++i) {
        b5::Item it;
        it.path = ownedRoot + L"\\p" + std::to_wstring(i) + L".lnk";
        it.sourcePath = it.path;
        it.ownedCopy = true;
        many.push_back(std::move(it));
      }
      w.SetModel(many, ownedRoot);
      w.SetGrid(GridSpec{3, 3});
      w.SetExpanded(true);
      w.RelayoutAndRedraw();
      const int perPage = (int)w.layout().perPage;   // 容量（不是 itemsOnPage：最后一页会变小）
      Check(L"A2 跨页前置：3×3 下 12 项确实分成两页", perPage > 0 && (int)many.size() > perPage,
            L"perPage=" + std::to_wstring(perPage));
      if (perPage > 0 && (int)many.size() > perPage) {
        w.SetPage(1);
        const RECT c0 = w.layout().cells[0];
        b5::DropTargetInfo in2 = w.QueryDropTargetInfo(POINT{c0.left + 4, c0.top + 4}, false);
        const int ins2 = b5::InsertionIndexFor(in2, false);
        Check(L"A2 跨页前置：第 2 页首格左半边 ⇒ 页内插入位 0", ins2 == 0,
              L"ins=" + std::to_wstring(ins2));
        const std::wstring crossFile = MakeFile(sandbox + L"\\src\\cross-page.txt", "X");
        const bool acc2 = w.AcceptDropFiles({crossFile}, ins2);
        const std::wstring atBase = ((size_t)perPage < w.model().size())
                                        ? w.model()[(size_t)perPage].sourcePath
                                        : std::wstring(L"<越界>");
        const bool landed = acc2 && (int)w.model().size() == (int)many.size() + 1 &&
                            (size_t)perPage < w.model().size() &&
                            _wcsicmp(atBase.c_str(), crossFile.c_str()) == 0;
        Check(L"A2 跨页拖入：插入位换算为全局下标（落在第 2 页首格，不是第 1 页）", landed,
              L"size=" + std::to_wstring(w.model().size()) + L" perPage=" +
                  std::to_wstring(perPage) + L" page=" + std::to_wstring(w.page()) +
                  L" atBase=" + atBase + L" want=" + crossFile);
        // 同一口径的另一半：**格号 → 条目下标**也必须按容量换算（修前第 2 页第 1 格
        // 会指向 `1*itemsOnPage+0`，即第 1 页的第 4 项）。
        w.LaunchCell(0, false);
        Check(L"A2 跨页：第 2 页第 1 格指向全局第 perPage 项（不是第 1 页第 4 项）",
              w.lastLaunchedItemIndex() == perPage,
              L"lastLaunched=" + std::to_wstring(w.lastLaunchedItemIndex()) + L" 期望=" +
                  std::to_wstring(perPage));
        // 等后台复制收尾，避免把线程留给后面的用例
        const double tc = NowMs();
        while (w.pendingDropCopies() == 0 && NowMs() - tc < 3000) Sleep(10);
        w.PumpDropCompletions();
      }
      w.SetPage(savedPage);
      w.SetModel(savedModel, ownedRoot);
      w.RelayoutAndRedraw();
    }

    w.UnregisterDropTarget();
  }

  // ---------------------------------------------------------------------
  // A2 · 路径安全（2026-10-25 P2 回归）
  // ---------------------------------------------------------------------
  {
    Check(L"A2 路径安全：owned 子目录判定为真", b5::IsUnderRoot(L"C:\\owned\\a.txt", L"C:\\owned"));
    Check(L"A2 路径安全：`..` 不能穿透 owned 根",
          !b5::IsUnderRoot(L"C:\\owned\\..\\Windows\\a.exe", L"C:\\owned"));
    Check(L"A2 路径安全：前缀相近但不是子目录",
          !b5::IsUnderRoot(L"C:\\ownedX\\a.txt", L"C:\\owned"));
  }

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
      Check(L"A2 多窗口：两个窗口都接受拖入", da && db);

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
      Check(L"A2 多窗口：A 只拿到自己的结果（不串窗）", hasLeaf(wa, L"only-a.txt") && !hasLeaf(wa, L"only-b.txt"),
            L"A 条目数=" + std::to_wstring(wa.model().size()));
      Check(L"A2 多窗口：B 只拿到自己的结果（不串窗）", hasLeaf(wb, L"only-b.txt") && !hasLeaf(wb, L"only-a.txt"),
            L"B 条目数=" + std::to_wstring(wb.model().size()));
    } else {
      Check(L"A2 多窗口：两个窗口创建成功", false, L"Create 返回 false");
    }
  }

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
    Check(L"N-05 空闲窗口收到完成消息并自动保存副本路径",
          notified && w.model().size() == 3 && w.model()[1].path == copy &&
          w.model()[1].ownedCopy && !w.model()[1].placeholderId &&
          ReadPersistedOrder(store, &disk) && disk == Paths(w.model()));
    if (!notified) w.PumpDropCompletions();  // 单独判定后续的撤销用例
    const std::vector<std::wstring> expected{init[1].path, copy, init[0].path};
    Check(L"N-03 撤销排序只恢复原有项的相对顺序，新项保留插入位置",
          w.Undo() && Paths(w.model()) == expected && ReadContent(copy) == "INSERTED");
    Check(L"N-03 撤销后仍持久化全部条目", ReadPersistedOrder(store, &disk) && disk == expected);
  }

  {
    w.SetModel({init[0]}, ownedRoot);
    w.undoStackClearForTest();
    w.SortModel(true);
    const auto src = MakeFile(sandbox + L"\\src\\pending-p1.txt", "P1");
    const bool accepted = w.AcceptDropFiles({src}, -1);
    std::vector<std::wstring> disk;
    Check(L"P1 占位不写盘", accepted && ReadPersistedOrder(store, &disk) &&
          disk == std::vector<std::wstring>{init[0].path});
    Check(L"P1 复制中拒绝移除且不入栈", accepted &&
          !w.InvokeMenuItem(1, FolderWindow::kMenuRemoveRef) && w.undoDepth() == 1);
    FolderConfig pending;
    b5::ToConfig(w.model(), &pending);
    Check(L"P1 复制期间另存也跳过占位", pending.items.size() == 1 &&
          pending.items.front().path == init[0].path && pending.items.front().order == 0);
    w.SortModel(true);
    const double start = NowMs();
    while (accepted && w.pendingDropCopies() == 0 && NowMs() - start < 3000) Sleep(5);
    w.PumpDropCompletions();
    Check(L"P1 完成后撤销只还原排序", w.Undo() && w.model().size() == 2 &&
          w.model()[1].ownedCopy && !w.model()[1].placeholderId);
  }

  {
    w.SetModel({init[0], init[1], init[2]}, ownedRoot);
    w.undoStackClearForTest();
    const auto target = w.model()[1].itemId;
    const auto neighbor = w.model()[2].itemId;
    const bool shifted = w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    Check(L"P1 菜单目标移位仍修改原条目", shifted &&
          w.InvokeMenuItem(1, FolderWindow::kMenuRename, target) && w.model().size() == 2 &&
          w.model()[0].itemId == target && !w.model()[0].display.empty() &&
          w.model()[1].display == init[2].display);
    Check(L"P1 菜单目标消失不移除邻居", w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef) &&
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
    Check(L"N-03 复制中排序，完成后撤销不会复活占位",
          accepted && w.Undo() && Paths(w.model()) == expected && w.model()[2].ownedCopy &&
          !w.model()[2].missing && !w.model()[2].placeholderId && ReadContent(copy) == "DONE");
    Check(L"N-03 撤销后磁盘保留副本路径", ReadPersistedOrder(store, &disk) && disk == expected);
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
    Check(L"N-06 新拖入项按名称排序为 A、Z", accepted &&
          w.InvokePanelMenuItem(FolderWindow::kPanelMenuSortByName) && Paths(w.model()) == named);
    Check(L"N-06 按添加顺序恢复 Z、A，并保存副本路径",
          w.InvokePanelMenuItem(FolderWindow::kPanelMenuSortByAdded) && Paths(w.model()) == added &&
          ReadPersistedOrder(store, &disk) && disk == added);
    Check(L"N-06 撤销添加顺序排序恢复 A、Z", w.Undo() && Paths(w.model()) == named &&
          ReadPersistedOrder(store, &disk) && disk == named);
  }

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
    Check(L"P2 无归属结果不留下孤立副本", accepted && ready && w.model().size() == 1 &&
          !Exists(ownedRoot + L"\\1-orphan.txt") && noStaging());
    Check(L"P2 保留源、外部引用和同名旧文件", ReadContent(source) == "SOURCE" &&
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
    Check(L"P2 定稿前同名文件出现，另取新名且不覆盖", accepted && w.model().size() == 1 &&
          ReadContent(old) == "OLD" && ReadContent(w.model()[0].path) == "NEW" &&
          w.model()[0].path == ownedRoot + L"\\1-late-name.txt" && noStaging());
  }
  {
    FolderWindow slow;
    const bool created = slow.Create(hInst, 440, 340);
    Check(L"P2 超时夹具窗口已创建", created);
    if (created) {
      Quiesce(&slow);
      slow.SetModel({}, ownedRoot);
      const auto src = MakeFile(sandbox + L"\\src\\stalled.txt", "ORIGINAL");
      auto gate = std::make_shared<std::atomic_int>(0);
      slow.BeforeDropPostForTest([gate] {
        gate->store(1);
        const auto limit = GetTickCount64() + 3000;
        while (gate->load() == 1 && GetTickCount64() < limit) Sleep(5);
      });
      const bool accepted = slow.AcceptDropFiles({src}, 0);
      const double start = NowMs();
      while (accepted && !gate->load() && NowMs() - start < 3000) Sleep(5);
      Check(L"P2 暂存完成但尚未发布", accepted && gate->load() == 1 &&
            slow.UnfinishedDrops() == 1 && !noStaging());
      const double finish = NowMs();
      slow.FinishDropCopies(GetTickCount64() + 30);
      const double elapsed = NowMs() - finish;
      Check(L"P2 超时退出有界且清除占位", elapsed < 1200 && slow.model().empty() &&
            !slow.AcceptDropFiles({src}, 0), std::to_wstring(elapsed));
      slow.Destroy();
      gate->store(2);
      const double drain = NowMs();
      while (gate.use_count() > 1 && NowMs() - drain < 3000) Sleep(5);
      Check(L"P2 窗口销毁后迟到结果自行清理", gate.use_count() == 1 && noStaging() &&
            ReadContent(src) == "ORIGINAL" && !Exists(ownedRoot + L"\\stalled.txt"));
    }
  }

  {
    FolderWindow copying;
    const bool created = copying.Create(hInst, 440, 340);
    Check(L"P2 取消夹具窗口已创建", created);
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
      Check(L"P2 复制回调取消后无部分文件且跳过后续任务", started && entered->load() &&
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
    Check(L"N-04 退出前收齐成功副本并清除失败占位", lock != INVALID_HANDLE_VALUE && accepted &&
          Paths(w.model()) == expected && ReadContent(expected[0]) == "ONE" &&
          ReadContent(expected[1]) == "TWO" && ReadPersistedOrder(store, &disk) && disk == expected);
    const bool saved = store.SaveAtomic(&werr);
    w.Destroy();
    Check(L"N-04 移走源文件后重读配置，仍引用两份副本",
          saved && DeleteFileW(first.c_str()) && DeleteFileW(second.c_str()) &&
          ReadPersistedOrder(store, &disk) && disk == expected && Exists(disk[0]) && Exists(disk[1]));
  }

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
    Check(injectBreak ? L"[破坏] 故意错的期望值（磁盘条目数 = 实际+1）"
                      : L"[自证] 正确期望值（磁盘条目数 == 实际）",
          caught, L"负向用例");
    if (!injectBreak) {
      Check(L"负向自证：正确期望值确实被判绿（对照 break 模式会红）", caught,
            caught ? L"已报绿" : L"控制组自己红了（夹具不可信！）");
    }
  }

  g_table += L"checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(g_bad) + L"\n";
  // 报告写不出来 = 证据缺失，本身就算一条失败（不能"跑完就算数"）
  if (!WriteReport(dir, L"b5-drop-report.txt", g_table)) ++g_bad;
  Log::Info(L"test-drop 完成 checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

// ===========================================================================
// --test-undo（A14）
// ===========================================================================
int RunTestUndo(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"undo-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-undo 开始，输出目录: " + dir);
  g_table += L"# B5 test-undo 判定表（A14 / 设计-v6 §7.9.1 三条边界用例）\n";

  const std::wstring sandbox = MakeSandbox(L"undo");
  const std::wstring ownedRoot = sandbox + L"\\owned";
  ConfigStore store;
  store.path = sandbox + L"\\folders.json";

  FolderWindow w;
  const HINSTANCE hInst = GetModuleHandleW(nullptr);
  if (!w.Create(hInst, 420, 320)) {
    Check(L"挂件窗口创建", false, L"Create 返回 false");
    return 2;
  }
  Quiesce(&w);
  std::wstring werr;
  w.SetPersistHook([&store] { return &store.EnsurePrimaryFolder(); },
                   [&store, &werr] { return store.SaveAtomic(&werr); });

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
    Check(L"A14 前置：3 次破坏性操作都进了撤销栈", depth == 3,
          L"depth=" + std::to_wstring(depth));
    const auto orderAfterOps = JoinLeaves(w.model());
    Check(L"A14 三次操作后状态确实变了", orderAfterOps != order0,
          L"now=" + orderAfterOps);

    // 逐步还原：每次只退一步
    const bool u1 = w.Undo();
    const size_t d1 = w.undoDepth();
    const bool u2 = w.Undo();
    const size_t d2 = w.undoDepth();
    const bool u3 = w.Undo();
    const size_t d3 = w.undoDepth();
    Check(L"A14 撤销 1/3 成功且只退一步", u1 && d1 == 2, L"depth=" + std::to_wstring(d1));
    Check(L"A14 撤销 2/3 成功且只退一步", u2 && d2 == 1, L"depth=" + std::to_wstring(d2));
    Check(L"A14 撤销 3/3 成功且栈清空", u3 && d3 == 0, L"depth=" + std::to_wstring(d3));
    Check(L"A14 三步还原后条目表回到操作前", JoinLeaves(w.model()) == order0,
          L"now=" + JoinLeaves(w.model()) + L"  want=" + order0);
    Check(L"A14 还原后 owned 副本文件回来了（移除引用连带的删除被撤销）", Exists(removedPath),
          removedPath);
    std::vector<std::wstring> disk;
    ReadPersistedOrder(store, &disk);
    bool diskOk = disk.size() == w.model().size();
    if (diskOk) {
      for (size_t i = 0; i < disk.size(); ++i)
        if (_wcsicmp(disk[i].c_str(), w.model()[i].path.c_str()) != 0) diskOk = false;
    }
    Check(L"A14 还原后**落盘正确**（磁盘 == 界面）", diskOk,
          L"disk=" + std::to_wstring(disk.size()) + L" ui=" + std::to_wstring(w.model().size()));
    Check(L"A14 栈空后再撤销 → 明确返回 false（不崩溃、不静默）", !w.Undo());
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
    Check(L"A14 边界②：前置 —— 目标文件确实已被用户删掉", !Exists(dest));

    const bool undone = w.Undo();
    Check(L"A14 边界②（目标已删）：撤销成功", undone);
    Check(L"A14 边界②：**只还原面板引用**（条目回来了）", w.model().size() == before,
          L"size=" + std::to_wstring(w.model().size()));
    Check(L"A14 边界②：提示里**明说**「原目标已不在」",
          w.lastUndoMessage().find(L"已不在") != std::wstring::npos, w.lastUndoMessage());
    Check(L"A14 边界②：不谎称文件已恢复（自己不重建一个假目标）", !Exists(dest));
  }

  // ---- 用例 3：目标仍存在还原（按 effect 反做）----
  {
    const std::wstring dest = sandbox + L"\\src\\still-there.lnk";
    MakeFile(dest, "copy");
    w.undoStackClearForTest();
    const size_t n0 = w.model().size();
    // copy 语义：条目不动；撤销 = 删掉目标那一份
    w.simulateDragOutCopyForTest(0, dest);
    Check(L"A14 边界③：前置 —— 目标文件存在", Exists(dest));
    const bool undone = w.Undo();
    Check(L"A14 边界③（目标仍在，copy）：撤销成功", undone);
    Check(L"A14 边界③：按 effect 反做 —— 删掉拖出去的那一份", !Exists(dest));
    Check(L"A14 边界③：copy 撤销**不动条目**（条目数不变）", w.model().size() == n0,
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
    Check(L"A14 排序撤销：前置 —— 顺序确实变了", afterMove != before,
          L"after=" + afterMove);
    w.Undo();
    Check(L"A14 排序撤销：顺序逐项回到操作前", JoinLeaves(w.model()) == before,
          L"now=" + JoinLeaves(w.model()) + L" want=" + before);
    std::vector<std::wstring> disk;
    ReadPersistedOrder(store, &disk);
    bool diskOk = disk.size() == w.model().size();
    if (diskOk)
      for (size_t i = 0; i < disk.size(); ++i)
        if (_wcsicmp(disk[i].c_str(), w.model()[i].path.c_str()) != 0) diskOk = false;
    Check(L"A14 排序撤销后落盘正确", diskOk);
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
    Check(L"P2-C 前置：移除引用建立了 owned 备份", !bak.empty(), bak);
    Check(L"P2-C 前置：条目已从面板移除", w.model().size() + 1 == before,
          L"size=" + std::to_wstring(w.model().size()));
    if (!bak.empty()) DeleteFileW(bak.c_str());   // 模拟备份被外部清掉
    Check(L"P2-C 前置：备份文件确实已不存在", bak.empty() || !Exists(bak), bak);

    const bool ok = w.Undo();
    Check(L"P2-C 备份丢失时撤销仍成功（不整体放弃）", ok);
    Check(L"P2-C 条目**照常还原**回面板", w.model().size() == before,
          L"size=" + std::to_wstring(w.model().size()));
    Check(L"P2-C 提示如实说明「需重新拖入」",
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
    Check(L"X-04 前置：移除引用建立备份并移出条目",
          !bak.empty() && Exists(bak) && w.model().empty(),
          L"bak=" + bak + L" size=" + std::to_wstring(w.model().size()));
    // 新拖入的同名文件合法地占用已空出的 owned 路径
    MakeFile(originalPath, "NEW-CONTENT");
    const std::string occupiedContent = ReadContent(originalPath);
    const bool refused = !w.Undo();
    Check(L"X-04 原路径被新文件占用 ⇒ 撤销拒绝恢复旧条目（不产生指向新文件的健康条目）",
          refused && w.model().empty(),
          L"undo=" + std::wstring(refused ? L"false" : L"true") +
              L" size=" + std::to_wstring(w.model().size()));
    Check(L"X-04 撤销记录保留、可重试（不弹栈）", w.undoDepth() == 1,
          L"depth=" + std::to_wstring(w.undoDepth()));
    Check(L"X-04 旧副本仍在备份、占用路径的新文件未被覆盖",
          Exists(bak) && Exists(originalPath) && occupiedContent == "NEW-CONTENT",
          L"bakExists=" + std::to_wstring(Exists(bak) ? 1 : 0) + L" newContent=" +
              std::wstring(occupiedContent.begin(), occupiedContent.end()));

    // 移走占用文件后重试：旧条目与旧内容恢复，备份被消费
    DeleteFileW(originalPath.c_str());
    const bool retried = w.Undo();
    Check(L"X-04 移走占用文件后重试撤销成功并恢复旧条目",
          retried && w.model().size() == 1 && w.model()[0].path == originalPath &&
              !w.model()[0].missing,
          L"undo=" + std::to_wstring(retried ? 1 : 0) + L" size=" +
              std::to_wstring(w.model().size()));
    const std::string restoredContent = ReadContent(originalPath);
    Check(L"X-04 恢复的是旧内容（OLD-CONTENT）", restoredContent == "OLD-CONTENT",
          L"content=" + std::wstring(restoredContent.begin(), restoredContent.end()));
    Check(L"X-04 重试成功后备份已被消费", !Exists(bak), L"bak=" + bak);
  }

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
    Check(L"N-08 剪贴板占用时返回失败，不清空或写入", !copiedWhileBusy && calls == L"O");
    busy = false;
    calls.clear();
    const bool rejected = copy();
    Check(L"N-08 写入失败时返回失败并关闭剪贴板", !rejected && !received && calls == L"OESC");
    rejectData = false;
    calls.clear();
    const bool copied = copy();
    Check(L"N-08 写入成功时移交句柄并关闭剪贴板", copied && received && calls == L"OESC");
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
    Check(L"N-08 内存剪贴板收到完整 Unicode 路径及终止符", exact);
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
    Check(L"P5 保存失败精确回滚未初始化的条目表",
          !storage.Commit({candidate}, Failure::Rollback) && !first.hasItems && first.items.empty());
    active = &second;
    Check(L"P5 重新获取配置，待重试结果只写当前文件夹",
          !storage.Commit({candidate}, Failure::RetryLater) && second.hasItems &&
          second.items.size() == 1 && second.items.front().path == candidate.path &&
          first.items.empty() && saves == 2);
    active = nullptr;
    Check(L"P5 目标配置已消失时不调用保存", !storage.Commit({}, Failure::Rollback) && saves == 2);

    b5::UndoBackups backups;
    const auto path = MakeFile(sandbox + L"\\backup-direct.txt", "DIRECT");
    const auto bak = backups.Backup(path);
    const auto occupied = MakeFile(path, "OCCUPIED");
    const auto result = backups.Restore(bak, path);
    backups.Clear();
    Check(L"P5 恢复冲突后清理保留原备份与占用文件",
          result == b5::UndoBackups::RestoreResult::Retry && ReadContent(bak) == "DIRECT" &&
          ReadContent(occupied) == "OCCUPIED");
    const auto abandoned = backups.Backup(occupied);
    backups.Clear();
    Check(L"P5 仅清理本实例未请求恢复的备份",
          !abandoned.empty() && !Exists(abandoned) && ReadContent(bak) == "DIRECT");
  }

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
    Check(L"N-02 前置：已锁定配置，且栈中有旧记录", lock != INVALID_HANDLE_VALUE && depth == 1);
    Check(L"P1 保存失败拒绝重命名", !w.InvokeMenuItem(0, FolderWindow::kMenuRename) &&
          w.model()[0].display == it.display && w.undoDepth() == depth);
    Check(L"P1 保存失败拒绝排序", !w.InvokePanelMenuItem(FolderWindow::kPanelMenuSortByName) &&
          w.undoDepth() == depth);
    Check(L"P1 保存失败撤销可重试", !w.Undo() && w.undoDepth() == depth);
    const bool removed = w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    Check(L"N-02 移除失败，原条目与副本不变", !removed && w.model().size() == 1 &&
          w.model()[0].path == it.path && ReadContent(it.path) == "KEEP");
    Check(L"N-02 旧撤销记录保留，未新增移除记录",
          w.undoDepth() == depth && w.topRemoveBackupForTest().empty());
    std::vector<std::wstring> disk;
    const std::vector<std::wstring> expected{it.path};
    Check(L"N-02 磁盘配置未变", ReadPersistedOrder(store, &disk) && disk == expected);
    Check(L"N-02 后续保存不会补写失败的移除",
          store.SaveAtomic(&werr) && ReadPersistedOrder(store, &disk) && disk == expected);
    Check(L"N-02 解锁后可正常移除", w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef) &&
          w.model().empty() && !Exists(it.path) && w.undoDepth() == depth + 1 &&
          ReadPersistedOrder(store, &disk) && disk.empty());
    lock = CreateFileW(store.path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool restored = w.Undo();
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    Check(L"P1 文件已恢复但未保存时报告失败且不重复移动", lock != INVALID_HANDLE_VALUE &&
          !restored && w.undoDepth() == depth && ReadContent(it.path) == "KEEP" &&
          w.model().size() == 1 && ReadPersistedOrder(store, &disk) && disk.empty());
    Check(L"P1 下次保存写回恢复结果", store.SaveAtomic() &&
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
    Check(L"N-01 备份占用时拒绝撤销并提示重试",
          tryLockedUndo() && w.lastUndoMessage().find(L"重试") != std::wstring::npos);
    Check(L"N-01 保留记录和备份，条目表与磁盘未变",
          w.model().empty() && w.undoDepth() == depth + 1 && w.topRemoveBackupForTest() == bak &&
          ReadContent(bak) == "KEEP" && ReadPersistedOrder(store, &disk) && disk.empty());
    Check(L"N-01 解锁后重试，恢复原内容并仅弹一条记录",
          w.Undo() && w.undoDepth() == depth && w.model().size() == 1 && !w.model()[0].missing &&
          !Exists(bak) && ReadContent(it.path) == "KEEP" &&
          ReadPersistedOrder(store, &disk) && disk == expected);

    // 再次移除后遇到同样的占用，这次不重试就退出。
    w.InvokeMenuItem(0, FolderWindow::kMenuRemoveRef);
    bak = w.topRemoveBackupForTest();
    const bool failed = tryLockedUndo();
    w.Destroy();
    Check(L"N-01 未重试就退出仍保留可恢复的副本", failed && ReadContent(bak) == "KEEP");
    if (!bak.empty()) DeleteFileW(bak.c_str());  // 只清理本用例的沙盒文件
  }

  // ---- 负向自证 ----
  {
    // 与 --test-drop 同一口径：正常模式用**正确**期望值（必须绿），break 模式故意用错的（必须红）
    const size_t expectDepth = injectBreak ? 99 : w.undoDepth();
    const bool caught = (w.undoDepth() == expectDepth);
    Check(injectBreak ? L"[破坏] 故意错的期望值（undoDepth == 99）"
                      : L"[自证] 正确期望值（undoDepth 与自身一致）",
          caught, L"depth=" + std::to_wstring(w.undoDepth()));
    if (!injectBreak) {
      Check(L"负向自证：控制组该项必须为绿（break 模式下同一判据会红）", caught,
            caught ? L"已报绿" : L"控制组自己红了（夹具不可信！）");
    }
  }

  g_table += L"checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(g_bad) + L"\n";
  if (!WriteReport(dir, L"b5-undo-report.txt", g_table)) ++g_bad;
  Log::Info(L"test-undo 完成 checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

}  // namespace mf
