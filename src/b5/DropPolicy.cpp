#include "b5/DropPolicy.h"
#include "b5/UndoStack.h"

namespace mf::b5 {

bool AcceptsDrop(const DropTargetInfo& info) {
  // 拖到面板 / 图标块 / 某个条目格上都算"放进这个文件夹"。
  //   注意 **不收** info.isPanel==false 且 isIconTile==false 且 cell<0 的情况：
  //   那是"窗口范围内但没有任何语义"的位置（展开时的空白等），接了用户会以为丢进去了。
  if (info.isPanel || info.isIconTile) return true;
  return info.cell >= 0;
}

int InsertionIndexFor(const DropTargetInfo& info, bool rightHalf) {
  // cell<0（拖到面板空白/图标块）= 追加到末尾
  if (info.cell < 0) return info.itemCount < 0 ? 0 : info.itemCount;
  int idx = info.cell + (rightHalf ? 1 : 0);
  if (idx < 0) idx = 0;
  if (idx > info.itemCount) idx = info.itemCount;
  return idx;
}

DWORD AllowedEffectsForDropIn() {
  // FD-03 / §7.9：拖入一律**复制**，不提供"移动源文件"选项。
  return DROPEFFECT_COPY;
}

DWORD InitialEffectForDragOut(bool itemIsOwnedCopy) {
  // owned 副本：目标可自由选择复制或移动（用户把快捷方式"拿到桌面"是常见预期）
  // 非 owned（如指向 C:\Windows\System32\notepad.exe 的条目）：**只允许复制**，
  //   绝不把系统文件从 System32 搬走。
  return itemIsOwnedCopy ? kDragOutAllowedDefault : DROPEFFECT_COPY;
}

DropEffect EffectFromDoDragDropResult(DWORD result, DWORD allowed) {
  const DWORD eff = result & allowed;
  // 多位置位时取**最破坏性**的那个，宁可多记一条撤销记录也不要漏记
  if (eff & DROPEFFECT_MOVE) return DropEffect::Move;
  if (eff & DROPEFFECT_COPY) return DropEffect::Copy;
  if (eff & DROPEFFECT_LINK) return DropEffect::Link;
  return DropEffect::None;
}

bool ShouldRemoveItemAfterDragOut(DropEffect e) {
  // §7.9.1 第 3 条：copy / link 后条目与副本都保留；只有 move 才同步移除条目。
  return e == DropEffect::Move;
}

}  // namespace mf::b5
