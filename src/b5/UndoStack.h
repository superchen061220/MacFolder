#pragma once
// MacFolder · b5/UndoStack.h
// B5（2026-10-17）· 撤销栈（F6 / D17 / 验收 A14）—— **设计-v6 §7.9.1 的唯一实现**。
//
// 契约要点（§7.9.1，逐条对应到本文件的类型与函数）：
//   ① 拖出的 effect **三分**（copy / move / link），栈条目记 `{op:'dragOut', itemPath,
//      ownedCopyPath?, destPath, effect}` —— 见 `DragOutRecord`；
//      且"**不得假定**我们给了 CF_HDROP 就是复制"：effect 由调用方从 DoDragDrop 结果读回后传入。
//   ② 撤销前**先检查 destPath 是否仍存在** —— 存在则按 effect 反做；不存在则**只还原面板引用**
//      并给出"原目标已不在"的提示 —— 见 `PlanDragOutUndo` 的返回值 `UndoOutcome::DestGone`。
//   ③ 拖出 = **复制语义**：owned 副本与条目都保留；只有"移除引用"才删 owned 副本，
//      且撤销时**同时恢复引用与副本** —— 见 `RemoveItemRecord` / `PlanRemoveUndo`。
//
// 本层同样是**纯逻辑**（不做 IO）：磁盘动作由调用方按计划执行。理由见 ItemModel.h。

#include <deque>
#include <string>
#include <vector>

#include "b5/ItemModel.h"

namespace mf::b5 {

// 拖出时目标实际采用的 effect（**必须**来自 DoDragDrop 的返回值，不得臆测）
enum class DropEffect { Copy, Move, Link, None };

// 撤销动作的类别。每一种都对应一条"破坏性操作"（A14 的"逐步还原"）。
enum class UndoKind { Reorder, Remove, Rename, DragOut };

// 单个条目在操作前的快照（撤销时要**逐字段**还原，不能只还原 path）
struct ItemSnapshot {
  Item item;
  int index = 0;   // 操作前它在条目表里的位置
};

struct ReorderRecord {
  std::vector<uint64_t> before;  // 仅记录顺序，文件路径和复制状态以撤销时为准
};

struct RemoveRecord {
  ItemSnapshot removed;
  std::wstring ownedCopyPath;   // 被连带删除的 owned 副本（空 = 没删文件）
  bool ownedDeleted = false;    // 是否真的删掉了文件（撤销时要把它恢复回来）
  // ⚠ B5 实测补上（--test-undo 抓到）：直接 DeleteFile 之后，撤销时**没有东西可恢复**，
  //   只能提示"副本已不在"，与设计-v6 §7.3「撤销时同时恢复引用与副本」不符。
  //   现在删除前先把文件改名为同目录隐藏备份，这里记它的路径；撤销成功后备份消耗掉。
  std::wstring ownedBackupPath;
};

struct RenameRecord {
  ItemSnapshot before;
  std::wstring newDisplay;
};

struct DragOutRecord {
  // §7.9.1 第 1 条原文的字段：{op:'dragOut', itemPath, ownedCopyPath?, destPath, effect}
  std::wstring itemPath;
  std::wstring ownedCopyPath;   // 空串 = 该条目没有 owned 副本
  std::wstring destPath;        // 目标落点（可能为空：某些目标不给路径）
  DropEffect effect = DropEffect::None;
  bool itemRemoved = false;     // §7.9.1 第 3 条：move 且条目同步移除时为 true
  ItemSnapshot removed;         // itemRemoved 时被移除的那一项（用于还原引用）
};

struct UndoRecord {
  UndoKind kind = UndoKind::Reorder;
  ReorderRecord reorder;
  RemoveRecord remove;
  RenameRecord rename;
  DragOutRecord dragOut;
  std::wstring label;   // 给用户的说明（toast / 日志）
};

// 撤销的执行计划：调用方照着做 IO，然后（可选）刷新条目表。
enum class UndoOutcome {
  Ok,          // 常规还原
  DestGone,    // §7.9.1 第 2 条：destPath 已不存在 ⇒ **只还原面板引用**
  Nothing,     // 无可执行动作（例如目标不存在且条目本来就在）
  NeedFile,    // 需要把文件从 destPath 搬回 / 删除，但文件已不在
};

struct UndoPlan {
  UndoOutcome outcome = UndoOutcome::Nothing;
  bool deleteDestFile = false;    // copy/link 的撤销：删掉 destPath 那一份
  bool moveDestBack = false;      // move 的撤销：把 destPath 搬回 ownedCopyPath
  bool restoreOwnedCopy = false;  // 移除引用 / move 的撤销：恢复 owned 副本文件
  std::wstring restoreCopyFrom;   // 从哪恢复（移除引用 = ownedBackupPath；move = destPath）
  std::wstring restoreCopyTo;     // 恢复到哪（ownedCopyPath）
  // 备份已被消耗（恢复成功）⇒ 调用方要把备份文件路径清掉，避免下次又"恢复"一遍同一份
  bool consumeBackup = false;
  std::vector<Item> itemsAfter;   // 撤销后的条目表（已按记录还原好，调用方直接采用）
  std::wstring message;           // 要提示用户的文案（§7.9.1 要求 DestGone 时明说）
};

// 判据函数（纯）：§7.9.1 第 2 条
//   destExists 由调用方查盘后传入 —— **判定本身不在这里做 IO**，但"必须先查再还原"的顺序由
//   PlanDragOutUndo 的签名强制：没有 destExists 就进不来。
UndoPlan PlanDragOutUndo(const DragOutRecord& rec, bool destExists,
                         const std::vector<Item>& currentItems);
UndoPlan PlanRemoveUndo(const RemoveRecord& rec, bool ownedCopyExists,
                        const std::vector<Item>& currentItems);
UndoPlan PlanRenameUndo(const RenameRecord& rec, const std::vector<Item>& currentItems);
ReorderRecord CaptureOrder(const std::vector<Item>& items);
UndoPlan PlanReorderUndo(const ReorderRecord& rec, const std::vector<Item>& currentItems);

class UndoStack {
 public:
  // D17：作用域 = **本次运行会话内**。上限只是防内存无限增长（用户连拖 1000 次也够用）。
  static constexpr size_t kMaxDepth = 256;

  UndoStack() = default;

  void Push(UndoRecord rec);
  // 取出栈顶（不弹出）。调用方执行完**必须**要么调用 CommitPop()，要么调用 DiscardPop()。
  //   为什么分成两步：如果"取出即弹出"，一旦执行撤销时失败（文件被占用），
  //   这条记录就永久丢失了 —— 用户再按 Ctrl+Z 也回不去（A14 的"逐步还原"会断链）。
  bool Peek(UndoRecord* out) const;
  void CommitPop();
  void DiscardPop();
  void Clear();
  size_t depth() const { return items_.size(); }
  bool empty() const { return items_.empty(); }

 private:
  std::deque<UndoRecord> items_;
};

// 文案（§7.9.1 第 3 条的"文案约束"：不得出现"移动源文件"字样）
std::wstring DragOutToast(DropEffect e, const std::wstring& dest);
const wchar_t* UndoKindName(UndoKind k);

}  // namespace mf::b5
