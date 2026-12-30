#pragma once
// MacFolder · b5/DropPolicy.h
// B5（2026-10-17）· 拖放判定的**纯逻辑**部分（不碰 OLE、不碰窗口）。
//
// 为什么单独一层：OLE 那部分（IDropTarget / DoDragDrop）必须在有窗口的进程里跑，
//   但其中真正决定"丢什么、算哪种 effect、哪些该拒绝"的判断是纯函数 ——
//   把它们放在这里，b5-test-core 就能穷举，而不必靠"拖一次看看"。

#include <windows.h>
// DROPEFFECT_* 定义在 oleidl.h（不由 windows.h 带入），OLE 拖放相关类型一律走 ole2.h
#include <ole2.h>

#include <string>
#include <vector>

namespace mf::b5 {

enum class DropEffect;

// ---- 拖入 ----
struct DropTargetInfo {
  bool isPanel = false;    // 落在展开面板上（可接受）
  bool isIconTile = false; // 落在收起态图标块上（也可接受：拖到图标 = 加入）
  int cell = -1;           // 落在第几个条目格上（≥0 ⇒ 插入到该位置）
  int itemCount = 0;       // 当前条目数（用于把 cell 换成插入缝隙）
  bool rightHalf = false;  // 光标落在 cell 的右半区（严格大于中线）
};

// 目标窗格能不能接：面板 / 图标块 / 条目格，其余一律不接（HTCLIENT 之外或空处）。
bool AcceptsDrop(const DropTargetInfo& info);

// cell → 插入缝隙。落在某格左半边 = 插到它前面，右半边 = 后面。
//   把"插到第 3 项前面"与"插到第 4 项前面"区分开，才能表达"放在两者之间"。
int InsertionIndexFor(const DropTargetInfo& info, bool rightHalf);

// 外部拖入时的 effect 选择：只给 COPY（设计-v3 FD-03：**不提供移动选项**）
DWORD AllowedEffectsForDropIn();

// ---- 拖出 ----
// 给 IDataObject 的 Preferred DropEffect（设计-v6 §7.9：CF_HDROP + Preferred DropEffect）
DWORD InitialEffectForDragOut(bool itemIsOwnedCopy);
// 把 DoDragDrop 的返回值映射成三分 effect。
//   ⚠ §7.9.1 原文："**不得假定**我们给了 CF_HDROP 就是复制" ——
//   所以这里只认调用方传回来的**实际**结果；多个位同时置位时按 MOVE > COPY > LINK 取值
//   （Windows 的 DoDragDrop 成功时只置一个位；同时置位说明夹具/目标不合规，按最破坏性的算）。
DropEffect EffectFromDoDragDropResult(DWORD result, DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_MOVE);

// 拖出后的条目处置（§7.9.1 第 3 条）：
//   copy/link ⇒ 条目保留；move ⇒ 条目**同步移除**（与"移动"自洽）
bool ShouldRemoveItemAfterDragOut(DropEffect e);

// 拖出前给用户的"是否允许移动"：
//   owned 副本可以被目标搬走（copy 语义下副本也保留，见 §7.9.1 第 3 条）。
constexpr DWORD kDragOutAllowedDefault = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;

}  // namespace mf::b5
