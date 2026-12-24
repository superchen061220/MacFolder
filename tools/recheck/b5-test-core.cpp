// MacFolder · tools/recheck/b5-test-core.cpp
// B5 · 条目模型 / 撤销栈 / 拖放策略的**纯逻辑**穷举测试（无窗口、无 OLE、无副作用）。
//
// 链接的是**产品源码本身**（src/b5/*.cpp + config/ConfigStore.cpp），不另写一份实现 ——
//   否则断言与产品必然分叉（KI-102 纪律："两处各写一份"= 破坏注入测不出来）。
//
// 用法：b5-test-core.exe <workdir>
// 退出码：0 = 全部通过；2 = 有 FAIL

#include <cstdio>
#include <string>
#include <vector>

#include <windows.h>

#include "b5/DropPolicy.h"
#include "b5/ItemModel.h"
#include "b5/UndoStack.h"
#include "config/ConfigStore.h"

using namespace mf::b5;

namespace {

int g_checks = 0;
int g_fails = 0;

// ⚠ 输出必须走**文件 + UTF-8 字节**，不能用 fwprintf 打控制台：
//   控制台代码页是 936，宽字符往 stdout 一送就被换成 '?'，中文断言名全变成 "????"
//   （实测：一次 8 条 FAIL 全部不可读，等于把诊断能力扔掉了）。写文件则逐字节可控。
FILE* g_out = nullptr;

void SetOutputDir(const std::wstring& dir) {
  const std::wstring p = dir + L"\\b5-test-core.log";
  _wfopen_s(&g_out, p.c_str(), L"wb");
}

void Emit(const std::wstring& s) {
  // UTF-16 → UTF-8（不经过任何代码页转换）
  const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string u8((size_t)(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u8.data(), n, nullptr, nullptr);
  if (g_out) fwrite(u8.data(), 1, u8.size(), g_out);
  // 同时给一份 ASCII 安全的行（控制台也就能看到"哪几条红了"）
  if (s.rfind(L"FAIL", 0) == 0) {
    fputs("[FAIL] (see log)\n", stdout);
  }
}

void Check(bool ok, const std::wstring& what, const std::wstring& detail = L"") {
  ++g_checks;
  if (!ok) ++g_fails;
  std::wstring line = ok ? L"PASS " : L"FAIL ";
  line += what;
  if (!detail.empty()) line += L"  |  " + detail;
  line += L"\n";
  Emit(line);
}

std::wstring Join(const std::vector<Item>& v) {
  std::wstring s;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) s += L",";
    const size_t sl = v[i].path.find_last_of(L"\\/");
    s += (sl == std::wstring::npos) ? v[i].path : v[i].path.substr(sl + 1);
  }
  return s;
}

std::vector<Item> Nine() {
  std::vector<std::wstring> p;
  for (int i = 0; i < 9; ++i) p.push_back(L"C:\\t\\i" + std::to_wstring(i) + L".exe");
  return BuildItems(p);
}

ItemSnapshot Snap(const Item& it, int idx) {
  ItemSnapshot s;
  s.item = it;
  s.index = idx;
  return s;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) {
    fputs("usage: b5-test-core.exe <workdir>\n", stderr);
    return 3;
  }
  CreateDirectoryW(argv[1], nullptr);
  SetOutputDir(argv[1]);

  // ===================== 1) ItemModel：显示名 =====================
  {
    Item a; a.path = L"C:\\x\\记事本.lnk";
    Check(DisplayNameFor(a) == L"记事本", L"显示名：.lnk 去扩展名", DisplayNameFor(a));
    Item b; b.path = L"C:\\x\\notepad.exe";
    Check(DisplayNameFor(b) == L"notepad", L"显示名：.exe 去扩展名", DisplayNameFor(b));
    Item c; c.path = L"C:\\x\\报告.final.docx";
    Check(DisplayNameFor(c) == L"报告.final", L"显示名：只去最后一段扩展名", DisplayNameFor(c));
    Item d; d.path = L"C:\\x\\noext"; d.display = L"自定义";
    Check(DisplayNameFor(d) == L"自定义", L"显示名：display 覆盖优先", DisplayNameFor(d));
    Item e; e.path = L"C:\\dir.with.dot\\file";
    Check(DisplayNameFor(e) == L"file", L"显示名：目录名里的点不算扩展名", DisplayNameFor(e));
  }

  // ===================== 2) ItemModel：拖入处置 =====================
  {
    Check(DecideIngest(L"C:\\a\\x.exe", false, false) == IngestAction::AddExeEntry,
          L"处置：.exe → 建条目（不复制实体）");
    Check(DecideIngest(L"C:\\a\\x.lnk", false, false) == IngestAction::CopyIntoOwned,
          L"处置：.lnk → 复制进 owned");
    Check(DecideIngest(L"C:\\a\\x.url", false, false) == IngestAction::CopyIntoOwned,
          L"处置：.url → 复制进 owned");
    Check(DecideIngest(L"C:\\a\\x.docx", false, false) == IngestAction::CopyIntoOwned,
          L"处置：文档 → 复制进 owned");
    Check(DecideIngest(L"C:\\a\\folder", true, false) == IngestAction::AskFolder,
          L"处置：文件夹 → 询问");
    Check(DecideIngest(L"C:\\a\\x.lnk", true, false) == IngestAction::CopyIntoOwned,
          L"处置：.lnk 即使带目录位也按文件处理（ISEQ 的 directory 位不可全信）");
    Check(DecideIngest(L"C:\\", true, false) == IngestAction::Reject, L"处置：驱动器根 → 拒绝");
    Check(DecideIngest(L"", false, false) == IngestAction::Reject, L"处置：空路径 → 拒绝");
    Check(DecideIngest(L"C:\\A\\X.EXE", false, false) == IngestAction::AddExeEntry,
          L"处置：扩展名大小写不敏感");
  }

  // ===================== 3) ItemModel：owned 副本路径规划 =====================
  {
    const std::wstring root = L"C:\\data\\owned";
    Check(PlanOwnedCopyPath(root, L"D:\\d\\a.lnk", {}) == L"C:\\data\\owned\\a.lnk",
          L"副本路径：根 + 文件名");
    std::vector<std::wstring> taken = {L"C:\\data\\owned\\a.lnk", L"C:\\data\\owned\\1-a.lnk"};
    Check(PlanOwnedCopyPath(root, L"D:\\d\\a.lnk", taken) == L"C:\\data\\owned\\2-a.lnk",
          L"副本路径：冲突时递增序号");
    Check(PlanOwnedCopyPath(L"C:\\data\\owned\\", L"D:\\d\\b.lnk", {}) == L"C:\\data\\owned\\b.lnk",
          L"副本路径：根结尾已有反斜杠不重复加");
    Check(PlanOwnedCopyPath(root, L"D:\\d\\A.lnk", {L"C:\\data\\owned\\a.lnk"}) ==
              L"C:\\data\\owned\\1-A.lnk",
          L"副本路径：重名判定大小写不敏感");
    Check(PlanOwnedCopyPath(root, L"", {}).empty(), L"副本路径：无文件名 → 空（调用方按失败处理）");
  }

  // ===================== 4) ItemModel：内部排序（50 次 + 对抗性）=====================
  {
    auto items = Nine();
    // 简单前移 / 后移
    Check(Join(MoveItem(items, 0, 3)) == L"i1.exe,i2.exe,i0.exe,i3.exe,i4.exe,i5.exe,i6.exe,i7.exe,i8.exe",
          L"排序：0 → 缝隙3", Join(MoveItem(items, 0, 3)));
    Check(Join(MoveItem(items, 8, 0)) == L"i8.exe,i0.exe,i1.exe,i2.exe,i3.exe,i4.exe,i5.exe,i6.exe,i7.exe",
          L"排序：8 → 缝隙0", Join(MoveItem(items, 8, 0)));
    Check(Join(MoveItem(items, 4, 4)) == Join(items), L"排序：缝隙==自身 ⇒ 原地不动");
    Check(Join(MoveItem(items, 4, 5)) == Join(items), L"排序：缝隙=自身+1 ⇒ 原地不动（不是「往后挪一格」）");
    // 越界夹取
    Check(MoveItem(items, -5, 0).size() == 9, L"排序：from 越界不丢条目");
    Check(MoveItem(items, 99, 99).size() == 9, L"排序：to 越界不丢条目");
    Check(MoveItem({}, 0, 0).empty(), L"排序：空表安全");
    Check(MoveItem(items, 0, 0).size() == 9, L"排序：单元素安全");

    // 50 次随机走位：任意一次都必须"条目集合不变、长度不变"（A11 零丢失的纯逻辑部分）
    int seed = 12345;
    bool allSame = true, allLen = true;
    std::vector<Item> cur = items;
    for (int k = 0; k < 50; ++k) {
      seed = seed * 1103515245 + 12345;
      const int from = (seed >> 8) % 9;
      seed = seed * 1103515245 + 12345;
      const int to = (seed >> 8) % 10;
      cur = MoveItem(cur, from, to);
      if (cur.size() != 9) allLen = false;
      // 多重集相等：每个原始路径都在且仅在一次
      for (const auto& o : items) {
        int n = 0;
        for (const auto& c : cur)
          if (c.path == o.path) ++n;
        if (n != 1) allSame = false;
      }
    }
    Check(allLen && allSame, L"排序：50 次随机走位后条目集合与数量不变（零丢失）");
  }

  // ===================== 5) ItemModel：IsUnderRoot（组件边界）=====================
  {
    Check(IsUnderRoot(L"C:\\owned\\a.lnk", L"C:\\owned"), L"前缀：正常命中");
    Check(IsUnderRoot(L"C:\\OWNED\\a.lnk", L"c:\\owned"), L"前缀：大小写不敏感");
    Check(!IsUnderRoot(L"C:\\ownedX\\a.lnk", L"C:\\owned"),
          L"前缀：**组件边界** —— C:\\ownedX 不在 C:\\owned 之下（否则移除引用会删错文件）");
    Check(!IsUnderRoot(L"C:\\owned", L"C:\\owned"), L"前缀：等于根本身不算在根之下");
    Check(!IsUnderRoot(L"C:\\a.lnk", L""), L"前缀：空根 → false");
  }

  // ===================== 6) 配置互转往返 =====================
  {
    mf::FolderConfig cfg;
    cfg.hasItems = true;
    cfg.items = {{L"C:\\data\\owned\\a.lnk", 5, L"", L""},
                 {L"C:\\Windows\\notepad.exe", 0, L"记事本", L""}};
    NormalizeItems(&cfg);
    const std::wstring root = L"C:\\data\\owned";
    auto items = FromConfig(cfg, root);
    Check(items.size() == 2, L"配置→条目：数量");
    Check(items[0].path == L"C:\\Windows\\notepad.exe", L"配置→条目：按 order 排序");
    Check(items[0].display == L"记事本", L"配置→条目：display 保留");
    Check(!items[0].ownedCopy, L"配置→条目：非 owned 路径标记正确");
    Check(items[1].ownedCopy, L"配置→条目：owned 路径被识别");

    mf::FolderConfig back;
    ToConfig(items, &back);
    Check(back.hasItems, L"条目→配置：hasItems=true");
    Check(back.items.size() == 2 && back.items[0].order == 0 && back.items[1].order == 1,
          L"条目→配置：order 连续 0..n-1");
    auto again = FromConfig(back, root);
    Check(Join(again) == Join(items), L"配置↔条目：往返顺序一致", Join(again));
  }

  // ===================== 7) DropPolicy =====================
  {
    DropTargetInfo in; in.isPanel = true; in.itemCount = 5;
    Check(AcceptsDrop(in), L"接不接：面板空白 → 接");
    DropTargetInfo tile; tile.isIconTile = true; tile.itemCount = 5;
    Check(AcceptsDrop(tile), L"接不接：收起态图标块 → 接");
    DropTargetInfo cell; cell.cell = 2; cell.itemCount = 5;
    Check(AcceptsDrop(cell), L"接不接：条目格 → 接");
    DropTargetInfo none; none.itemCount = 5;
    Check(!AcceptsDrop(none), L"接不接：无任何语义的位置 → **不接**");

    DropTargetInfo c; c.cell = 2; c.itemCount = 5;
    Check(InsertionIndexFor(c, false) == 2, L"插入位：左半边 → 插到该格之前");
    Check(InsertionIndexFor(c, true) == 3, L"插入位：右半边 → 插到该格之后");
    DropTargetInfo blank; blank.itemCount = 5;
    Check(InsertionIndexFor(blank, false) == 5, L"插入位：面板空白 → 追加到末尾");
    DropTargetInfo oob; oob.cell = 99; oob.itemCount = 5;
    Check(InsertionIndexFor(oob, true) == 5, L"插入位：越界夹取到 itemCount");

    Check(AllowedEffectsForDropIn() == DROPEFFECT_COPY,
          L"拖入 effect：只给 COPY（FD-03 不提供移动选项）");
    Check(InitialEffectForDragOut(true) == kDragOutAllowedDefault,
          L"拖出 effect：owned 副本允许复制/移动/链接");
    Check(InitialEffectForDragOut(false) == DROPEFFECT_COPY,
          L"拖出 effect：非 owned（系统文件）**只给 COPY**");

    Check(EffectFromDoDragDropResult(DROPEFFECT_COPY) == DropEffect::Copy, L"effect 回读：COPY");
    Check(EffectFromDoDragDropResult(DROPEFFECT_MOVE) == DropEffect::Move, L"effect 回读：MOVE");
    Check(EffectFromDoDragDropResult(DROPEFFECT_LINK, kDragOutAllowedDefault) == DropEffect::Link,
          L"effect 回读：LINK（拖出允许集含 LINK）");
    Check(EffectFromDoDragDropResult(DROPEFFECT_NONE) == DropEffect::None,
          L"effect 回读：NONE（目标拒收）");
    Check(EffectFromDoDragDropResult(DROPEFFECT_COPY | DROPEFFECT_MOVE) == DropEffect::Move,
          L"effect 回读：同时置位时取最破坏性的 MOVE");
    Check(EffectFromDoDragDropResult(DROPEFFECT_COPY, DROPEFFECT_MOVE) == DropEffect::None,
          L"effect 回读：不在允许集里的位被忽略");

    Check(!ShouldRemoveItemAfterDragOut(DropEffect::Copy), L"条目处置：copy → 保留");
    Check(!ShouldRemoveItemAfterDragOut(DropEffect::Link), L"条目处置：link → 保留");
    Check(ShouldRemoveItemAfterDragOut(DropEffect::Move), L"条目处置：move → 同步移除");
  }

  // ===================== 8) §7.9.1 第 2 条：撤销拖出的两种目标存在性 =====================
  {
    const std::vector<Item> cur = Nine();

    // (a) copy 且目标仍存在 ⇒ 删掉目标那一份
    DragOutRecord r;
    r.itemPath = L"C:\\t\\i0.exe"; r.destPath = L"D:\\Desktop\\i0.exe"; r.effect = DropEffect::Copy;
    UndoPlan p = PlanDragOutUndo(r, true, cur);
    Check(p.outcome == UndoOutcome::Ok && p.deleteDestFile && !p.moveDestBack,
          L"撤销拖出(copy,目标在)：删除目标副本");
    Check(p.itemsAfter.size() == 9, L"撤销拖出(copy)：条目数不变（复制不移除条目）");

    // (b) copy 但目标已被用户删掉 ⇒ 只还原引用 + 明说
    UndoPlan p2 = PlanDragOutUndo(r, false, cur);
    Check(p2.outcome == UndoOutcome::DestGone, L"撤销拖出(copy,目标已删)：判定 DestGone");
    Check(p2.message.find(L"已不在") != std::wstring::npos,
          L"撤销拖出(copy,目标已删)：提示词必须**明说**", p2.message);
    Check(!p2.deleteDestFile, L"撤销拖出(copy,目标已删)：不去删不存在的文件");

    // (c) link ⇒ 删链接，owned 副本不动
    DragOutRecord lk = r; lk.effect = DropEffect::Link; lk.ownedCopyPath = L"C:\\data\\owned\\i0.lnk";
    UndoPlan p3 = PlanDragOutUndo(lk, true, cur);
    Check(p3.deleteDestFile && !p3.restoreOwnedCopy, L"撤销拖出(link)：删链接、owned 副本不动");

    // (d) move 且条目被同步移除 ⇒ 文件搬回 + 引用还原
    DragOutRecord mv = lk; mv.effect = DropEffect::Move; mv.itemRemoved = true;
    mv.removed = Snap(cur[0], 0);
    std::vector<Item> afterRemove(cur.begin() + 1, cur.end());   // 移动后条目只剩 8 个
    UndoPlan p4 = PlanDragOutUndo(mv, true, afterRemove);
    // KI-237：搬回已经恢复了副本，不能再次从刚搬空的目标路径取文件。
    Check(p4.outcome == UndoOutcome::Ok && p4.moveDestBack && !p4.restoreOwnedCopy &&
              p4.restoreCopyFrom.empty(),
          L"撤销拖出(move,条目已移除)：文件只搬回一次");
    Check(p4.itemsAfter.size() == 9 && p4.itemsAfter[0].path == L"C:\\t\\i0.exe",
          L"撤销拖出(move)：引用恢复到原位", Join(p4.itemsAfter));

    // (e) move 但目标已不存在 ⇒ DestGone（§7.9.1 的"删了那个文件再按 Ctrl+Z"）
    UndoPlan p5 = PlanDragOutUndo(mv, false, afterRemove);
    Check(p5.outcome == UndoOutcome::DestGone, L"撤销拖出(move,目标已删)：DestGone");
    Check(p5.itemsAfter.size() == 9, L"撤销拖出(move,目标已删)：**只还原面板引用**");
    Check(!p5.restoreOwnedCopy, L"撤销拖出(move,目标已删)：不谎称文件已恢复");

    // (f) NONE ⇒ 无事可做
    DragOutRecord nn = r; nn.effect = DropEffect::None;
    Check(PlanDragOutUndo(nn, true, cur).outcome == UndoOutcome::Nothing,
          L"撤销拖出(NONE)：无需撤销");
  }

  // ===================== 9) 撤销移除引用（§7.3：引用 + 副本一并恢复）=====================
  {
    const auto cur = Nine();
    RemoveRecord rm;
    rm.removed = Snap(cur[4], 4);
    rm.ownedCopyPath = L"C:\\data\\owned\\i4.lnk";
    rm.ownedDeleted = true;
    // B5 复检修正后的契约：删除前先建备份，撤销时**从备份恢复**。
    //   （第一版这里 ownedBackupPath 为空，"没有备份"就等价于"恢复不了"，断言应走 NeedFile）
    rm.ownedBackupPath = L"C:\\data\\owned\\.i4.lnk.b5bak-1234";

    // ⚠ 实测教训（本夹具第一版）：这条一开始给的是 cur（i4 还在），于是"不重复"与
    //   "恢复副本"两个判据互相打架 —— 断言写得让人看不出在测什么。
    //   正确场景："移除之后"的条目表（不含 i4），撤销必须把它加回来且只加一个。
    std::vector<Item> without(cur.begin(), cur.begin() + 4);
    for (size_t i = 5; i < cur.size(); ++i) without.push_back(cur[i]);

    UndoPlan a = PlanRemoveUndo(rm, true, without);
    Check(a.outcome == UndoOutcome::Ok, L"撤销移除(有副本)：Ok");
    // 拆成两条并列断言：混成一条时看不出"是没恢复副本还是恢复到了错地方"
    Check(a.restoreOwnedCopy, L"撤销移除(有副本)：要恢复 owned 副本",
          L"restoreOwnedCopy=" + std::to_wstring(a.restoreOwnedCopy ? 1 : 0));
    Check(a.restoreCopyTo == rm.ownedCopyPath, L"撤销移除(有副本)：恢复到 ownedCopyPath",
          a.restoreCopyTo);
    Check(a.itemsAfter.size() == 9, L"撤销移除：**不产生重复条目**（只剩 8 项时加回 1 项）",
          Join(a.itemsAfter));

    for (const auto& c : a.itemsAfter) {
      int n = 0;
      for (const auto& o : a.itemsAfter)
        if (_wcsicmp(o.path.c_str(), c.path.c_str()) == 0) ++n;
      if (n != 1) { Check(false, L"撤销移除：每个条目只出现一次", c.path); break; }
    }

    UndoPlan b = PlanRemoveUndo(rm, true, without);
    Check(b.itemsAfter.size() == 9 && b.itemsAfter[4].path == L"C:\\t\\i4.exe",
          L"撤销移除：条目回到**原来的位置**（不是追加到末尾）", Join(b.itemsAfter));

    // "副本已不在"必须**单独构造**（连备份都没有）：直接把上面那条带备份的记录拿来测，
    //   现在会正确地"从备份恢复"，反而测不到 NeedFile 这条分支。
    RemoveRecord noBackup = rm;
    noBackup.ownedBackupPath.clear();
    UndoPlan c = PlanRemoveUndo(noBackup, false, without);
    Check(c.outcome == UndoOutcome::NeedFile, L"撤销移除(副本已不在且无备份)：如实报 NeedFile，不假称成功");

    // 有备份时必须走"恢复副本"这条路（这才是 §7.3 要求的"引用与副本一并恢复"）
    UndoPlan c2 = PlanRemoveUndo(rm, false, without);
    Check(c2.outcome == UndoOutcome::Ok && c2.restoreOwnedCopy &&
              c2.restoreCopyFrom == rm.ownedBackupPath,
          L"撤销移除(有备份)：从备份恢复副本（§7.3 引用与副本一并恢复）", c2.restoreCopyFrom);

    RemoveRecord noFile = rm; noFile.ownedDeleted = false;
    UndoPlan d = PlanRemoveUndo(noFile, false, without);
    Check(d.outcome == UndoOutcome::Ok && !d.restoreOwnedCopy,
          L"撤销移除(没删过副本)：只需恢复引用");
  }

  // ===================== 10) 撤销重命名 / 排序 =====================
  {
    auto cur = Nine();
    cur[2].display = L"新名字";
    RenameRecord rr;
    rr.before = Snap(Nine()[2], 2);   // 原名（空 = 用文件名）
    rr.newDisplay = L"新名字";
    UndoPlan a = PlanRenameUndo(rr, cur);
    Check(a.outcome == UndoOutcome::Ok && a.itemsAfter[2].display.empty(),
          L"撤销重命名：恢复原 display");

    for (size_t i = 0; i < cur.size(); ++i) cur[i].itemId = i + 1;
    const auto orr = CaptureOrder({cur[2], cur[0]});
    UndoPlan b = PlanReorderUndo(orr, {cur[0], cur[2]});
    Check(b.outcome == UndoOutcome::Ok && b.itemsAfter.size() == 2 &&
              b.itemsAfter[0].path == L"C:\\t\\i2.exe",
          L"撤销排序：按记录逐项还原");
    auto added = cur[2];
    added.itemId = 42;
    added.display = L"新拖入";
    const auto mixed = PlanReorderUndo(orr, {cur[0], added, cur[2]});
    Check(mixed.itemsAfter.size() == 3 && mixed.itemsAfter[0].itemId == cur[2].itemId &&
              mixed.itemsAfter[1].display == L"新拖入" && mixed.itemsAfter[2].itemId == cur[0].itemId,
          L"撤销排序：同路径新条目留在原位");
    const auto gone = PlanReorderUndo(orr, {cur[0], added});
    Check(gone.itemsAfter.size() == 2 && gone.itemsAfter[0].itemId == cur[0].itemId &&
              gone.itemsAfter[1].itemId == added.itemId, L"撤销排序：不复活已消失的条目");
  }

  // ===================== 11) 撤销栈的行为 =====================
  {
    UndoStack st;
    Check(st.empty(), L"撤销栈：初始为空");
    UndoRecord a; a.kind = UndoKind::Reorder;
    UndoRecord b; b.kind = UndoKind::Remove;
    // 7.9.1 用 Push 记录；栈顶是最新操作（LIFO ⇒ "逐步还原"）
    st.Push(a);
    st.Push(b);
    UndoRecord top;
    Check(st.Peek(&top) && top.kind == UndoKind::Remove, L"撤销栈：Peek 取**最新**一条（LIFO）");

    // 失败时 DiscardPop 不丢记录（A14「逐步还原」不能断链）
    st.DiscardPop();
    Check(st.depth() == 2, L"撤销栈：执行失败时记录**保留**（不静默丢弃）");
    st.CommitPop();
    Check(st.depth() == 1 && st.Peek(&top) && top.kind == UndoKind::Reorder,
          L"撤销栈：成功后才弹出，露出更早的一条");

    for (size_t i = 0; i < UndoStack::kMaxDepth + 10; ++i) st.Push(a);
    Check(st.depth() == UndoStack::kMaxDepth, L"撤销栈：深度有上限（防内存无限增长）");
    st.Clear();
    Check(st.empty(), L"撤销栈：Clear 清空");

    // 50 次连续「破坏性操作 → 撤销」：栈必须逐步清空而不是一次清完
    UndoStack st2;
    for (int i = 0; i < 50; ++i) {
      UndoRecord r; r.kind = UndoKind::Remove;
      st2.Push(r);
    }
    int undone = 0;
    while (!st2.empty()) { st2.CommitPop(); ++undone; }
    Check(undone == 50, L"撤销栈：50 次连续还原 = 50 次单步弹出", std::to_wstring(undone));
  }

  // ===================== 12) 文案约束（§7.9.1 第 3 条）=====================
  {
    Check(DragOutToast(DropEffect::Copy, L"D:\\桌面").find(L"已复制到") != std::wstring::npos,
          L"文案：copy 说「已复制到」");
    const std::wstring all = DragOutToast(DropEffect::Copy, L"x") + DragOutToast(DropEffect::Move, L"x") +
                             DragOutToast(DropEffect::Link, L"x") + DragOutToast(DropEffect::None, L"x");
    Check(all.find(L"移动源文件") == std::wstring::npos,
          L"文案：**不得出现「移动源文件」字样**（§7.9.1 硬约束）", all);
    Check(std::wstring(UndoKindName(UndoKind::DragOut)) == L"拖出", L"文案：撤销种类名可读");
  }

  Emit(L"b5-test-core done checks=" + std::to_wstring(g_checks) + L" fail=" +
       std::to_wstring(g_fails) + L"\n");
  if (g_out) fclose(g_out);
  printf("b5-test-core done checks=%d fail=%d\n", g_checks, g_fails);
  return g_fails == 0 ? 0 : 2;
}
