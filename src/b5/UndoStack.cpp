#include "b5/UndoStack.h"

#include <algorithm>
#include <unordered_map>

#include "common/Util.h"

namespace mf::b5 {
namespace {

// 把 snapshot 放回 items 的第 index 位（越界则追加到末尾）。
void InsertAt(std::vector<Item>* items, const ItemSnapshot& s) {
  int idx = s.index;
  if (idx < 0) idx = 0;
  if ((size_t)idx > items->size()) idx = (int)items->size();
  items->insert(items->begin() + idx, s.item);
}

// 在条目表里按 path 找（大小写不敏感）；找不到返回 -1。
int FindByPath(const std::vector<Item>& items, const std::wstring& path) {
  for (size_t i = 0; i < items.size(); ++i) {
    if (_wcsicmp(items[i].path.c_str(), path.c_str()) == 0) return (int)i;
  }
  return -1;
}

}  // namespace

// ---------------------------------------------------------------------------
// §7.9.1 第 2 条：撤销「拖出」—— **先查 destPath 是否存在，再决定反做方式**
// ---------------------------------------------------------------------------
UndoPlan PlanDragOutUndo(const DragOutRecord& rec, bool destExists,
                         const std::vector<Item>& currentItems) {
  UndoPlan p;
  p.itemsAfter = currentItems;

  if (!destExists) {
    // ---- "不存在（用户已删）⇒ 只还原面板引用" ----
    p.outcome = UndoOutcome::DestGone;
    // 2026-10-28（P0-1）：文案要明说"文件没回来"。原先只说"已恢复面板引用"，
    //   在 move 语义下条目会以健康外观回归，用户点它才失败（且只留一行日志）。
    p.message = L"原目标已不在，只恢复了面板引用（文件需重新拖入）";
    if (rec.itemRemoved) InsertAt(&p.itemsAfter, rec.removed);
    // 副本要不要恢复：move 语义下副本被搬走了，而落点也没了 ⇒ **无法**从落点找回。
    //   此时不谎称"已还原"，只还原引用并明说（与上面的 message 一致）。
    p.restoreOwnedCopy = false;
    return p;
  }

  switch (rec.effect) {
    case DropEffect::Copy:
      // 复制语义：拖出后条目与副本都在 ⇒ 撤销 = 删掉目标那一份
      p.outcome = UndoOutcome::Ok;
      p.deleteDestFile = true;
      p.message = L"已撤销：删除复制到 " + FileNameOf(rec.destPath) + L" 的副本";
      break;
    case DropEffect::Link:
      // 只建了链接，owned 副本没动 ⇒ 撤销 = 删掉那个链接
      p.outcome = UndoOutcome::Ok;
      p.deleteDestFile = true;
      p.message = L"已撤销：删除链接 " + FileNameOf(rec.destPath);
      break;
    case DropEffect::Move: {
      // 移动语义：如果条目被同步移除（§7.9.1 第 3 条），撤销 = 文件搬回 + 引用还原
      if (rec.itemRemoved) {
        p.outcome = UndoOutcome::Ok;
        p.moveDestBack = true;
        // 2026-10-28（P0-1）：这里**不能**再置 restoreOwnedCopy。
        //   调用方对 moveDestBack 做的就是 `MoveFileEx(destPath → ownedCopyPath)`，
        //   已经把副本搬回原位了；再让 restoreOwnedCopy 把 **同一个 destPath**
        //   当作"备份"去恢复一次，必然因源已不存在而失败 ⇒ 整次撤销被判失败
        //   （文件已经搬回、条目却没还原，且不弹栈，第二次撤销才自愈）。
        p.restoreOwnedCopy = false;
        InsertAt(&p.itemsAfter, rec.removed);
        p.message = L"已撤销：把 " + FileNameOf(rec.destPath) + L" 移回并恢复条目";
      } else {
        // 条目仍在（例如复制一份到回收站之外的普通移动失败场景）—— 目标存在但条目没动：
        //   此时"撤销拖出"没有可反做的引用变更，只有文件位置要回退。
        p.outcome = UndoOutcome::Ok;
        p.moveDestBack = true;
        p.message = L"已撤销：把 " + FileNameOf(rec.destPath) + L" 移回原位";
      }
      break;
    }
    case DropEffect::None:
    default:
      // 没有任何 effect = 拖动被目标拒绝/取消 ⇒ 本来就没发生破坏性操作
      p.outcome = UndoOutcome::Nothing;
      p.message = L"拖放未生效，无需撤销";
      break;
  }
  return p;
}

// ---------------------------------------------------------------------------
// §7.3：撤销「移除引用」—— 引用与 owned 副本**一并恢复**
// ---------------------------------------------------------------------------
UndoPlan PlanRemoveUndo(const RemoveRecord& rec, bool ownedCopyExists,
                        const std::vector<Item>& currentItems) {
  UndoPlan p;
  p.itemsAfter = currentItems;
  // 条目可能已经被别的操作改过：若它已经回来了，就不再插第二个（防重复条目）
  const bool alreadyThere = FindByPath(currentItems, rec.removed.item.path) >= 0;
  if (!alreadyThere) InsertAt(&p.itemsAfter, rec.removed);

  if (rec.ownedDeleted) {
    // 副本文件没了 ⇒ 撤不回来。**如实反映**，不假装还原成功。
    //
    // ⚠ 实测修正（--test-undo 抓到）：这里原先在"文件不存在"时直接判 NeedFile，
    //   而调用方传进来的 exists 是查 **ownedCopyPath** —— 但删除后磁盘上已经没有了，
    //   于是**每次**都判 NeedFile，撤销永远恢复不了副本（"那句提示"其实是缺陷的自白）。
    //   现在：存在备份就恢复备份（这才是 §7.3 要的"同时恢复引用与副本"），
    //   只有备份也没了才如实报 NeedFile。
    const bool haveBackup = !rec.ownedBackupPath.empty();
    p.restoreCopyTo = rec.ownedCopyPath;
    if (haveBackup) {
      p.outcome = UndoOutcome::Ok;
      p.restoreOwnedCopy = true;
      p.restoreCopyFrom = rec.ownedBackupPath;
      p.consumeBackup = true;
      p.message = L"已撤销：恢复条目与 owned 副本";
    } else if (ownedCopyExists) {
      // 文件居然还在（例如删除失败）⇒ 只需恢复引用
      p.outcome = UndoOutcome::Ok;
      p.restoreOwnedCopy = false;
      p.message = L"已撤销：恢复条目引用";
    } else {
      p.outcome = UndoOutcome::NeedFile;
      p.restoreOwnedCopy = false;
      p.message = L"条目已恢复，但 owned 副本已不在，请重新拖入该文件";
    }
  } else {
    p.outcome = UndoOutcome::Ok;
    p.message = L"已撤销：恢复条目引用";
  }
  return p;
}

UndoPlan PlanRenameUndo(const RenameRecord& rec, const std::vector<Item>& currentItems) {
  UndoPlan p;
  p.itemsAfter = currentItems;
  const int idx = FindByPath(currentItems, rec.before.item.path);
  if (idx >= 0) {
    p.itemsAfter[(size_t)idx].display = rec.before.item.display;
    p.outcome = UndoOutcome::Ok;
    p.message = L"已撤销重命名";
  } else {
    p.outcome = UndoOutcome::Nothing;
    p.message = L"条目已不在，重命名无需撤销";
  }
  return p;
}

ReorderRecord CaptureOrder(const std::vector<Item>& items) {
  ReorderRecord rec;
  rec.before.reserve(items.size());
  for (const auto& item : items) rec.before.push_back(item.itemId);
  return rec;
}

UndoPlan PlanReorderUndo(const ReorderRecord& rec, const std::vector<Item>& currentItems) {
  UndoPlan p;
  p.outcome = UndoOutcome::Ok;
  p.itemsAfter = currentItems;
  // N-03：只重排旧记录与当前列表共有的条目。新拖入项不挪位，失败的占位不复活。
  std::unordered_map<uint64_t, size_t> positions;
  for (size_t i = 0; i < currentItems.size(); ++i) positions.emplace(currentItems[i].itemId, i);
  std::vector<size_t> sources;
  for (const auto id : rec.before) {
    const auto it = positions.find(id);
    if (it != positions.end()) sources.push_back(it->second);
  }
  auto slots = sources;
  std::sort(slots.begin(), slots.end());
  for (size_t i = 0; i < slots.size(); ++i) p.itemsAfter[slots[i]] = currentItems[sources[i]];
  p.message = L"已撤销排序";
  return p;
}

// ---------------------------------------------------------------------------
void UndoStack::Push(UndoRecord rec) {
  items_.push_back(std::move(rec));
  while (items_.size() > kMaxDepth) items_.pop_front();
}

bool UndoStack::Peek(UndoRecord* out) const {
  if (items_.empty()) return false;
  if (out) *out = items_.back();
  return true;
}

void UndoStack::CommitPop() {
  if (!items_.empty()) items_.pop_back();
}

void UndoStack::DiscardPop() { /* 保留栈顶：失败时用户还能再试一次 */ }

void UndoStack::Clear() { items_.clear(); }

// ---------------------------------------------------------------------------
std::wstring DragOutToast(DropEffect e, const std::wstring& dest) {
  // §7.9.1 第 3 条：**文案约束** —— 不得出现"移动源文件"字样；复制要向用户明说"已复制到"
  const std::wstring where = dest.empty() ? std::wstring(L"目标位置") : dest;
  switch (e) {
    case DropEffect::Copy: return L"已复制到 " + where;
    case DropEffect::Move: return L"已移到 " + where;
    case DropEffect::Link: return L"已创建链接于 " + where;
    case DropEffect::None:
    default: return L"未接受拖放";
  }
}

const wchar_t* UndoKindName(UndoKind k) {
  switch (k) {
    case UndoKind::Reorder: return L"排序";
    case UndoKind::Remove: return L"移除引用";
    case UndoKind::Rename: return L"重命名";
    case UndoKind::DragOut: return L"拖出";
  }
  return L"?";
}

}  // namespace mf::b5
