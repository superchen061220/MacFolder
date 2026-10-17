// MacFolder · ui/FolderWindowB5.cpp
// B5（2026-10-17）· 拖放 / 内部排序 / 条目菜单 / 撤销 / 落盘 —— FolderWindow 的 B5 部分。
//
// 为什么单独一个文件而不是继续往 FolderWindow.cpp 里塞：
//   那个文件已 ~1500 行（窗口生命周期 + 动画 + 命中 + 鼠标 + 捕获，D24–D56 每轮都在改），
//   B5 是另一条关注点（数据变更契约）。分开后"每次写数据都必须落盘 + 记撤销"这条纪律
//   在一个文件里就能通读。
//
// 三条纪律（B5 的核心约束，后面每个函数都照它写）：
//   ① **改条目表只有两条出口**：ApplyModelAndPersist()（变了就落盘）与 undo_.Push()（变了就记撤销）。
//      不允许"改了界面但忘了落盘"（A11/A15 的"落盘正确"就是靠这条）。
//   ② **线程不碰窗口状态**：复制在别的线程做，但**只往队列里放结果**；
//      UI 线程在 WM_TIMER / 显式驱动时取结果。B5 第一版让 worker 直接改 model_，是错的。
//   ③ **effect 只认目标回报**（§7.9.1 第 1 条），不按我们的意图推断。

#include <shlobj_core.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <strsafe.h>

#include <algorithm>
#include <mutex>
#include <thread>

#include "common/Log.h"
#include "common/Util.h"
#include "ui/FolderWindow.h"

namespace mf {
namespace {

// ---------------------------------------------------------------------------
// b5::DropHost 的桥：把纯虚回调转到 FolderWindow 的**具名**成员上。
//   为什么需要这层：FolderWindow.h 要 include b5/OleDrop.h（为了持有 DropTarget 指针），
//   若让 FolderWindow 直接继承 DropHost 就是头文件互相依赖；用一个不依赖 FolderWindow.h
//   的小中介即可（它只持有指针）。
// ---------------------------------------------------------------------------
class FolderDropBridge final : public b5::DropHost {
 public:
  explicit FolderDropBridge(FolderWindow* w) : w_(w) {}
  b5::DropTargetInfo QueryDropTargetInfo(POINT pt, bool rightHalf) const override {
    return w_->QueryDropTargetInfo(pt, rightHalf);
  }
  bool OnDropFiles(const std::vector<std::wstring>& paths, int idx) override {
    return w_->AcceptDropFiles(paths, idx);
  }
  void OnDropHighlight(int index) override { w_->SetDropHighlight(index); }

 private:
  FolderWindow* w_ = nullptr;
};

FolderDropBridge* g_bridgeForWindow = nullptr;   // 单文件夹阶段只有一个窗口（B6 多文件夹时改成映射）

// 后台复制的完成通知队列（唯一被 worker 写、UI 线程读的地方，故加锁）
struct CopyResult {
  int placeholder = -1;
  std::wstring finalPath;   // 空 = 失败
};
std::mutex g_copyMutex;
std::vector<CopyResult> g_copyDone;

void PostCopyResult(int ph, const std::wstring& finalPath) {
  std::lock_guard<std::mutex> lk(g_copyMutex);
  g_copyDone.push_back(CopyResult{ph, finalPath});
}

// "是不是可执行文件"：只按后缀判（不查盘，避免 IO 时序影响判定）
bool LooksExecutable(const std::wstring& path) {
  const size_t dot = path.find_last_of(L'.');
  if (dot == std::wstring::npos) return false;
  return _wcsicmp(path.c_str() + dot, L".exe") == 0 || _wcsicmp(path.c_str() + dot, L".lnk") == 0 ||
         _wcsicmp(path.c_str() + dot, L".bat") == 0 || _wcsicmp(path.c_str() + dot, L".cmd") == 0;
}

}  // namespace

// ===========================================================================
// 模型 ↔ 渲染
// ===========================================================================
void FolderWindow::SetModel(std::vector<b5::Item> items, const std::wstring& ownedRoot) {
  model_ = std::move(items);
  ownedRoot_ = ownedRoot;
  b5::RefreshMissing(&model_);   // A7：目标已丢失的条目标灰显
  RebuildRenderItemsFromModel();
  RelayoutAndRedraw();
}

void FolderWindow::RebuildRenderItemsFromModel() {
  std::vector<Item> view;
  view.reserve(model_.size());
  for (const auto& m : model_) {
    Item it;
    it.name = b5::DisplayNameFor(m);
    it.entryPath = m.path;
    it.missing = m.missing;
    view.push_back(std::move(it));
  }
  // 走 B4 已有的 SetItems（它负责解析图标 + 重排），图标解析只在一处发生
  SetItems(std::move(view));
}

void FolderWindow::ApplyModelAndPersist(const std::wstring& why) {
  RebuildRenderItemsFromModel();
  if (persist_) {
    persist_(model_);
    Log::Info(L"B5 落盘: " + why + L"（" + std::to_wstring(model_.size()) + L" 个条目）");
  } else {
    // 没装落盘钩子通常意味着在探针里跑；仍记一条，避免"以为存了其实没存"
    Log::Warn(L"B5 未装落盘钩子，本条改动只存在于内存: " + why);
  }
}

int FolderWindow::CellToItemIndex(int cell) const {
  if (cell < 0) return -1;
  const int perPage = (int)layout_.itemsOnPage;
  if (perPage <= 0) return -1;
  const int idx = currentPage_ * perPage + cell;
  if (idx < 0 || idx >= (int)model_.size()) return -1;
  return idx;
}

std::wstring FolderWindow::DefaultOwnedRoot(const std::wstring& folderId) {
  return ConfigStore::DefaultRoot() + L"\\owned-" + (folderId.empty() ? L"g-01" : folderId);
}

// ===========================================================================
// 拖入（S3）
// ===========================================================================
b5::DropTargetInfo FolderWindow::QueryDropTargetInfo(POINT ptScreen, bool) const {
  b5::DropTargetInfo info{};
  info.itemCount = (int)model_.size();
  int cell = -1;
  const HitPart part = HitTestPart(ptScreen, &cell);
  if (part == HitPart::IconTile) {
    info.isIconTile = true;
    return info;
  }
  if (part == HitPart::Cell) {
    info.cell = cell;
    return info;
  }
  // ⚠ 展开态必须**同时**接受面板空白：否则拖到两个格子之间的缝里就被判 NONE，
  //   用户看到的是"拖到面板上却不让放"（手感问题，不是几何问题）。
  if (expanded_ && (layout_.panel.right - layout_.panel.left) > 0 &&
      PtInRect(&layout_.panel, ptScreen)) {
    info.isPanel = true;
    return info;
  }
  return info;
}

void FolderWindow::SetDropHighlight(int index) {
  if (index == dropIndex_) return;
  dropIndex_ = index;
  Log::Info(L"B5 拖入插入位: " + (index < 0 ? std::wstring(L"无") : std::to_wstring(index)));
}

bool FolderWindow::AcceptDropFiles(const std::vector<std::wstring>& paths, int insertionIndex) {
  if (paths.empty()) return false;
  std::vector<std::wstring> accepted;
  accepted.reserve(paths.size());
  for (const auto& p : paths) {
    const DWORD attr = GetFileAttributesW(p.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
      Log::Warn(L"B5 拖入：路径不存在，已忽略: " + p);
      continue;
    }
    const bool isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const b5::IngestAction act = b5::DecideIngest(p, isDir, false);
    if (act == b5::IngestAction::AskFolder) {
      // §7.9：文件夹要问"加入为子文件夹 / 忽略"；子文件夹是 v2 功能 ⇒ 本版忽略，但必须记日志
      Log::Info(L"B5 拖入：文件夹「" + p + L"」被忽略（加入子文件夹是 v2 功能，设计-v6 §7.9）");
      continue;
    }
    if (act == b5::IngestAction::Reject) {
      Log::Warn(L"B5 拖入：不支持的对象，已忽略: " + p);
      continue;
    }
    accepted.push_back(p);
  }
  if (accepted.empty()) {
    Log::Warn(L"B5 拖入：没有任何可接受的条目");
    return false;
  }

  // ---- A2：**先出占位条目**（≤300ms），复制在后台完成后替换 ----
  //   为什么不能同步复制完再建条目：几百 MB 的文档复制要数秒，那几秒里用户看不到任何反馈。
  int at = insertionIndex;
  std::vector<int> placeholders;
  for (const auto& p : accepted) {
    b5::Item ph;
    ph.path = p;           // 占位期间先指向源，图标能立刻出来
    ph.sourcePath = p;
    ph.missing = true;     // 占位：复制完成前不解锁"移除引用"的删文件逻辑
    int dest = (at < 0) ? (int)model_.size() : at;
    if (dest > (int)model_.size()) dest = (int)model_.size();
    model_.insert(model_.begin() + dest, std::move(ph));
    placeholders.push_back(dest);
    ++at;
  }
  ApplyModelAndPersist(L"拖入占位条目");

  // 后台复制：worker 只做文件 IO + 往队列里放结果，**不碰任何窗口状态**（纪律②）
  const std::wstring ownedRoot = ownedRoot_;
  std::thread([this, accepted, placeholders, ownedRoot]() {
    for (size_t i = 0; i < accepted.size() && i < placeholders.size(); ++i) {
      const std::wstring& src = accepted[i];
      const b5::IngestAction act = b5::DecideIngest(src, false, false);
      if (act != b5::IngestAction::CopyIntoOwned) {
        // .exe：不复制实体，直接定稿（worker 只投递结果，定稿仍在 UI 线程做）
        PostCopyResult(placeholders[i], src);
        continue;
      }
      PostCopyResult(placeholders[i], CopyIntoOwnedBlocking(src, ownedRoot));
    }
  }).detach();
  return true;
}

// 纯 IO：复制进 owned。**不读也不写任何成员**（只拿参数），可以由 worker 线程安全调用。
std::wstring FolderWindow::CopyIntoOwnedBlocking(const std::wstring& sourcePath,
                                                 const std::wstring& ownedRoot) {
  SHCreateDirectoryExW(nullptr, ownedRoot.c_str(), nullptr);
  // 先把目录里现有的名字收一遍（一次枚举，比"逐个试 1-、2-、3-"干净，也不会在并发时反复改集合）
  std::vector<std::wstring> taken;
  const std::wstring pattern = ownedRoot + L"\\*";
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      taken.push_back(ownedRoot + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  const std::wstring cand = b5::PlanOwnedCopyPath(ownedRoot, sourcePath, taken);
  if (cand.empty()) return std::wstring();
  if (!CopyFileW(sourcePath.c_str(), cand.c_str(), TRUE)) {   // bFailIfExists=TRUE：绝不覆盖
    Log::Error(std::wstring(L"B5 复制进 owned 失败: ") + LastErrorText() + L"  src=" + sourcePath);
    return std::wstring();
  }
  Log::Info(L"B5 已复制进 owned: " + cand);
  return cand;
}

void FolderWindow::PumpDropCompletions() {
  std::vector<CopyResult> done;
  {
    std::lock_guard<std::mutex> lk(g_copyMutex);
    if (g_copyDone.empty()) return;
    done.swap(g_copyDone);
  }
  bool changed = false;
  for (const auto& r : done) {
    if (r.placeholder < 0 || r.placeholder >= (int)model_.size()) continue;
    if (r.finalPath.empty()) {
      Log::Error(L"B5 拖入失败，移除占位: " + model_[(size_t)r.placeholder].sourcePath);
      model_.erase(model_.begin() + r.placeholder);
      // 后续占位下标要整体前移一位（否则结果会错位到别的条目上）
      {
        std::lock_guard<std::mutex> lk(g_copyMutex);
        for (auto& rest : done) {
          if (rest.placeholder > r.placeholder) --rest.placeholder;
        }
      }
      changed = true;
      continue;
    }
    auto& it = model_[(size_t)r.placeholder];
    it.path = r.finalPath;
    it.ownedCopy = b5::IsUnderRoot(r.finalPath, ownedRoot_);
    it.origin = it.ownedCopy ? b5::ItemOrigin::OwnedCopy : b5::ItemOrigin::External;
    it.missing = false;
    changed = true;
    Log::Info(L"B5 拖入完成: " + r.finalPath);
  }
  if (changed) ApplyModelAndPersist(L"拖入完成");
}

int FolderWindow::pendingDropCopies() const {
  std::lock_guard<std::mutex> lk(g_copyMutex);
  return (int)g_copyDone.size();
}

bool FolderWindow::RegisterDropTarget(std::wstring* err) {
  if (dropTarget_) return true;
  if (!hwnd_) {
    if (err) *err = L"窗口尚未创建";
    return false;
  }
  g_bridgeForWindow = new FolderDropBridge(this);
  dropTarget_ = new b5::DropTarget(g_bridgeForWindow, hwnd_);
  if (!dropTarget_->Register(err)) {
    dropTarget_->Release();
    dropTarget_ = nullptr;
    delete g_bridgeForWindow;
    g_bridgeForWindow = nullptr;
    return false;
  }
  return true;
}

void FolderWindow::UnregisterDropTarget() {
  if (dropTarget_) {
    dropTarget_->Unregister();
    dropTarget_->Release();
    dropTarget_ = nullptr;
  }
  delete g_bridgeForWindow;
  g_bridgeForWindow = nullptr;
}

// ===========================================================================
// 内部拖动排序（S2 · A11 的"面板内排序"那一半）
// ===========================================================================
int FolderWindow::InsertionIndexForPoint(POINT ptScreen) const {
  b5::DropTargetInfo info = QueryDropTargetInfo(ptScreen, false);
  if (!b5::AcceptsDrop(info)) return -1;
  return b5::InsertionIndexFor(info, false);
}

// ---- 重命名 / 移除引用（菜单动作的真正实现；每条都落盘 + 记撤销）----
std::wstring FolderWindow::RenameTarget(int idx) const {
  // 本版的重命名入口：在文件名基础上加" (已重命名)"后缀作为**确定性**的改动，
  //   这样 --test-undo 可以在无人值守下断言"改名生效 + 撤销还原"。
  //   真实交互（就地编辑框）归 B7b 的细节层；此处先把**语义与落盘**做对。
  if (idx < 0 || idx >= (int)model_.size()) return std::wstring();
  const b5::Item& it = model_[(size_t)idx];
  std::wstring base = it.display.empty() ? b5::DisplayNameFor(it) : it.display;
  return base + L"(已重命名)";
}

void FolderWindow::ApplyRename(int idx, const std::wstring& newName) {
  if (idx < 0 || idx >= (int)model_.size()) return;
  b5::RenameRecord rec;
  rec.before.item = model_[(size_t)idx];
  rec.before.index = idx;
  rec.newDisplay = newName;
  model_[(size_t)idx].display = newName;
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Rename;
  ur.rename = std::move(rec);
  ur.label = L"重命名";
  undo_.Push(std::move(ur));
  ApplyModelAndPersist(L"重命名 → " + newName);
}

void FolderWindow::ApplyRemoveReference(int idx) {
  if (idx < 0 || idx >= (int)model_.size()) return;
  b5::RemoveRecord rec;
  rec.removed.item = model_[(size_t)idx];
  rec.removed.index = idx;
  // §7.3：移除引用**连带删除 owned 副本**（否则 owned 目录会积累孤儿文件）
  //   只删**我们自己的**副本；指向系统/用户文件的条目（.exe、非 owned 路径）只删引用。
  if (model_[(size_t)idx].ownedCopy && b5::IsUnderRoot(model_[(size_t)idx].path, ownedRoot_)) {
    rec.ownedCopyPath = model_[(size_t)idx].path;
    rec.ownedDeleted = DeleteFileW(rec.ownedCopyPath.c_str()) != FALSE;
    if (!rec.ownedDeleted) {
      Log::Warn(std::wstring(L"B5 移除引用：owned 副本删不掉（可能被占用）: ") + LastErrorText() +
                L"  " + rec.ownedCopyPath);
    }
  }
  model_.erase(model_.begin() + idx);
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Remove;
  ur.remove = std::move(rec);
  ur.label = L"移除引用";
  undo_.Push(std::move(ur));
  ApplyModelAndPersist(L"移除引用");
}

// ===========================================================================
// 撤销（S7 · F6 / D17 / A14）
// ===========================================================================
bool FolderWindow::Undo() {
  b5::UndoRecord rec;
  if (!undo_.Peek(&rec)) {
    Log::Info(L"B5 撤销：栈为空，无操作可撤销");
    return false;
  }
  b5::UndoPlan plan;
  switch (rec.kind) {
    case b5::UndoKind::Reorder:
      plan = b5::PlanReorderUndo(rec.reorder);
      break;
    case b5::UndoKind::Rename:
      plan = b5::PlanRenameUndo(rec.rename, model_);
      break;
    case b5::UndoKind::Remove: {
      const bool exists = !rec.remove.ownedDeleted ||
                          GetFileAttributesW(rec.remove.ownedCopyPath.c_str()) != INVALID_FILE_ATTRIBUTES;
      plan = b5::PlanRemoveUndo(rec.remove, exists, model_);
      break;
    }
    case b5::UndoKind::DragOut: {
      // §7.9.1 第 2 条：**必须先查 destPath 是否存在**，再决定怎么反做。
      //   这里就是那次查盘 —— 顺序由 PlanDragOutUndo 的签名强制（没有 destExists 进不去）。
      const bool exists = !rec.dragOut.destPath.empty() &&
                          GetFileAttributesW(rec.dragOut.destPath.c_str()) != INVALID_FILE_ATTRIBUTES;
      plan = b5::PlanDragOutUndo(rec.dragOut, exists, model_);
      break;
    }
    default:
      break;
  }

  // 先做文件动作（失败就不弹栈，用户还能再试 —— 见 UndoStack::Peek 的注释）
  bool fileOk = true;
  if (plan.deleteDestFile && !rec.dragOut.destPath.empty()) {
    // 目标那一份是我们拖出去的副本/链接：删掉它。删不掉（被占用）就**不弹栈**。
    fileOk = DeleteFileW(rec.dragOut.destPath.c_str()) != FALSE;
    if (!fileOk) Log::Warn(std::wstring(L"B5 撤销拖出：删除目标失败 ") + LastErrorText());
  }
  if (plan.moveDestBack && !rec.dragOut.destPath.empty() && !rec.dragOut.ownedCopyPath.empty()) {
    fileOk = MoveFileExW(rec.dragOut.destPath.c_str(), rec.dragOut.ownedCopyPath.c_str(),
                         MOVEFILE_REPLACE_EXISTING) != FALSE;
    if (!fileOk) Log::Warn(std::wstring(L"B5 撤销拖出：搬回失败 ") + LastErrorText());
  }
  if (!fileOk) {
    Log::Error(L"B5 撤销：文件动作失败，本轮不弹栈（可重试）");
    return false;
  }

  // 再应用条目表
  model_ = std::move(plan.itemsAfter);
  undo_.CommitPop();
  ApplyModelAndPersist(std::wstring(L"撤销") + b5::UndoKindName(rec.kind));
  Log::Info(L"B5 撤销完成: " + plan.message);
  lastUndoMessage_ = plan.message;
  return true;
}

// ===========================================================================
// 拖出（S4 · A11 的另一半）
// ===========================================================================
bool FolderWindow::StartDragOut(int cell) {
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return false;
  const b5::Item it = model_[(size_t)idx];
  // ⚠ 设计-v6 §7.9.1 第 3 条：非 owned 条目（如 System32 里的程序）**只允许复制**，
  //   绝不能把系统文件从原处搬走。
  const DWORD allowed = b5::InitialEffectForDragOut(it.ownedCopy);
  Log::Info(L"B5 拖出开始: " + it.path + L"（允许 effect=" + std::to_wstring(allowed) + L"）");

  DWORD raw = DROPEFFECT_NONE;
  const b5::DropEffect eff = b5::DoDragOut(hwnd_, {it.path}, allowed, &raw);

  if (eff == b5::DropEffect::None) {
    Log::Info(L"B5 拖出：未完成（用户取消或目标拒收）");
    return false;
  }

  // §7.9.1 第 3 条：move ⇒ 条目**同步移除**；copy/link ⇒ 条目与 owned 副本都保留
  if (b5::ShouldRemoveItemAfterDragOut(eff)) {
    b5::DragOutRecord rec;
    rec.itemPath = it.path;
    rec.ownedCopyPath = it.ownedCopy ? it.path : std::wstring();
    // destPath：DoDragDrop 不回报落点路径。本版如实留空并在文案里说明 —— 不编一个"看起来对"的路径
    rec.destPath.clear();
    rec.effect = eff;
    rec.itemRemoved = true;
    rec.removed.item = it;
    rec.removed.index = idx;
    model_.erase(model_.begin() + idx);
    b5::UndoRecord ur;
    ur.kind = b5::UndoKind::DragOut;
    ur.dragOut = std::move(rec);
    ur.label = L"拖出（移动）";
    undo_.Push(std::move(ur));
    ApplyModelAndPersist(L"拖出移动 → 条目同步移除");
  } else {
    // copy/link：什么都不改（条目保留、owned 副本保留），但**仍记一条撤销**以便用户"取消刚才的复制"
    b5::DragOutRecord rec;
    rec.itemPath = it.path;
    rec.ownedCopyPath = it.ownedCopy ? it.path : std::wstring();
    rec.destPath.clear();
    rec.effect = eff;
    rec.itemRemoved = false;
    b5::UndoRecord ur;
    ur.kind = b5::UndoKind::DragOut;
    ur.dragOut = std::move(rec);
    ur.label = L"拖出（复制）";
    undo_.Push(std::move(ur));
    Log::Info(L"B5 拖出完成（复制语义）：条目与副本都保留；提示= " +
              b5::DragOutToast(eff, L"目标位置"));
  }
  if (dragOutFinished_) dragOutFinished_(cell, eff);
  return true;
}



bool FolderWindow::BeginInternalDrag(int cell) {
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return false;
  idrag_.active = true;
  idrag_.from = idx;
  idrag_.moved = false;
  idrag_.threshold = (std::max)((int)GetSystemMetrics(SM_CXDRAG), (int)GetSystemMetrics(SM_CYDRAG));
  GetCursorPos(&idrag_.start);   // 读光标不是注入输入（附录 C 禁的是 SendInput 一类）
  Log::Info(L"B5 内部拖动候选：条目 #" + std::to_wstring(idx));
  return true;
}

void FolderWindow::UpdateInternalDrag(POINT ptScreen) {
  if (!idrag_.active) return;
  if (!idrag_.moved) {
    if (std::abs(ptScreen.x - idrag_.start.x) <= idrag_.threshold &&
        std::abs(ptScreen.y - idrag_.start.y) <= idrag_.threshold) {
      return;
    }
    idrag_.moved = true;
    Log::Info(L"B5 内部拖动开始");
  }
  const int ins = InsertionIndexForPoint(ptScreen);
  if (ins >= 0) SetDropHighlight(ins);
}

void FolderWindow::CancelInternalDrag() {
  if (!idrag_.active) return;
  idrag_.active = false;
  idrag_.moved = false;
  idrag_.from = -1;
  SetDropHighlight(-1);
  Log::Info(L"B5 内部拖动取消");
}

bool FolderWindow::CommitInternalDrag(POINT ptScreen) {
  if (!idrag_.active) return false;
  const int from = idrag_.from;
  const bool moved = idrag_.moved;
  int to = InsertionIndexForPoint(ptScreen);
  idrag_.active = false;
  idrag_.moved = false;
  idrag_.from = -1;
  SetDropHighlight(-1);

  // 没过阈值 = 点击，不是拖动（与挂件本体拖动同一口径）
  if (!moved || from < 0 || to < 0) {
    Log::Info(L"B5 内部拖动：未移动（按点击处理）");
    return false;
  }
  // 插入位是"缝隙编号"，而条目是全局下标 —— 必须把当前页内的缝隙换成全局下标
  const int perPage = (int)layout_.itemsOnPage;
  const int pageBase = (perPage > 0) ? currentPage_ * perPage : 0;
  const int toGlobal = pageBase + to;
  if (toGlobal == from || toGlobal == from + 1) {
    Log::Info(L"B5 内部拖动：落点即原位，无需改动");
    return false;
  }

  // 记撤销：操作前的完整顺序（逐项快照，撤销时**逐项**还原）
  b5::ReorderRecord rec;
  for (size_t i = 0; i < model_.size(); ++i) {
    b5::ItemSnapshot s;
    s.item = model_[i];
    s.index = (int)i;
    rec.before.push_back(s);
  }
  model_ = b5::MoveItem(model_, from, toGlobal);
  if (model_.size() != rec.before.size()) {
    // 不该发生；真发生了宁可回滚也不要把条目弄丢（A11「零丢失」）
    Log::Error(L"B5 内部拖动：重排后条目数变化，已回滚");
    model_.clear();
    for (const auto& s : rec.before) model_.push_back(s.item);
    RebuildRenderItemsFromModel();
    return false;
  }
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Reorder;
  ur.reorder = std::move(rec);
  ur.label = L"排序";
  undo_.Push(std::move(ur));

  ApplyModelAndPersist(L"内部排序 " + std::to_wstring(from) + L" → " + std::to_wstring(toGlobal));
  return true;
}

// ===========================================================================
// 条目菜单（S5 · F2 / D16 冻结清单）
// ===========================================================================
const std::vector<std::wstring>& FolderWindow::MenuLabels() {
  // ⚠ 项与项序 = 设计-v6 §3 冻结清单，**不得改动顺序**（A15 按它判）
  static const std::vector<std::wstring> kLabels = {
      L"重命名", L"移除引用", L"打开所在目录", L"复制路径", L"以管理员运行", L"属性",
  };
  return kLabels;
}

int FolderWindow::ShowItemMenu(int cell) {
  if (injectedMenuChoice_ != -2) {   // 夹具注入：不弹真实菜单
    const int id = injectedMenuChoice_;
    injectedMenuChoice_ = -2;
    menuCell_ = cell;
    return id;
  }
  if (!hwnd_) return kMenuNone;
  menuCell_ = cell;

  HMENU menu = CreatePopupMenu();
  if (!menu) return kMenuNone;
  const auto& labels = MenuLabels();
  for (size_t i = 0; i < labels.size(); ++i) {
    // 失效条目：只留"移除引用"与"属性"可用（灰显其余，而不是让用户点了没反应）
    bool enabled = true;
    const int idx = CellToItemIndex(cell);
    if (cell >= 0 && idx >= 0 && model_[(size_t)idx].missing) {
      enabled = (idForIndex((int)i) == kMenuRemoveRef) || (idForIndex((int)i) == kMenuProperties);
    }
    AppendMenuW(menu, MF_STRING | (enabled ? MF_ENABLED : MF_GRAYED), (UINT_PTR)idForIndex((int)i),
                labels[i].c_str());
  }
  POINT pt{};
  GetCursorPos(&pt);
  // TPM_RETURNCMD：阻塞取值；不要 TPM_NONOTIFY（我们要返回值）
  const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                                        pt.x, pt.y, hwnd_, nullptr);
  DestroyMenu(menu);
  Log::Info(L"B5 条目菜单：选择 id=" + std::to_wstring(cmd) + L"（cell=" + std::to_wstring(cell) + L"）");
  return cmd == 0 ? kMenuNone : cmd;
}

int FolderWindow::idForIndex(int i) {
  // 菜单项 id 与标签顺序一一对应（kMenuRename..kMenuProperties 是连续的 1..6）
  return kMenuRename + i;
}

bool FolderWindow::InvokeMenuItem(int cell, int id) {
  const int idx = CellToItemIndex(cell);
  if (id == kMenuNone) return false;
  if (idx < 0) {
    Log::Warn(L"B5 菜单动作：条目下标无效");
    return false;
  }
  const b5::Item before = model_[(size_t)idx];

  switch (id) {
    case kMenuOpenFolder: {
      // 打开所在目录：用参数列表调 explorer（**不注入输入**，附录 C）
      wchar_t dir[MAX_PATH]{};
      StringCchCopyW(dir, MAX_PATH, before.path.c_str());
      PathRemoveFileSpecW(dir);
      if (!dir[0]) return false;
      ShellExecuteW(hwnd_, L"open", dir, nullptr, nullptr, SW_SHOWNORMAL);
      Log::Info(L"B5 打开所在目录: " + std::wstring(dir));
      return true;
    }
    case kMenuCopyPath: {
      if (!OpenClipboard(hwnd_)) return false;
      EmptyClipboard();
      const size_t bytes = (before.path.size() + 1) * sizeof(wchar_t);
      HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
      if (g) {
        auto* p = (wchar_t*)GlobalLock(g);
        if (p) {
          memcpy(p, before.path.c_str(), bytes);
          GlobalUnlock(g);
          SetClipboardData(CF_UNICODETEXT, g);
        } else {
          GlobalFree(g);
        }
      }
      CloseClipboard();
      Log::Info(L"B5 复制路径: " + before.path);
      return true;
    }
    case kMenuRunAsAdmin: {
      // 只对可执行文件有意义（.exe / .lnk）；文档没有"管理员"概念
      const bool isExe = LooksExecutable(before.path);
      if (!isExe) {
        Log::Info(L"B5 以管理员运行：该条目不是可执行文件，已忽略: " + before.path);
        return false;
      }
      SHELLEXECUTEINFOW si{};
      si.cbSize = sizeof(si);
      si.lpVerb = L"runas";   // 会弹 UAC，这是用户明确点菜单触发的，不是偷偷提权
      si.lpFile = before.path.c_str();
      si.nShow = SW_SHOWNORMAL;
      si.hwnd = hwnd_;
      const BOOL ok = ShellExecuteExW(&si);
      Log::Info(std::wstring(L"B5 以管理员运行: ") + (ok ? L"已提交" : L"失败 ") + before.path);
      return ok != FALSE;
    }
    case kMenuProperties: {
      // SHObjectProperties 不注入输入，只弹系统属性对话框
      const BOOL ok = SHObjectProperties(hwnd_, SHOP_FILEPATH, before.path.c_str(), nullptr);
      Log::Info(L"B5 属性对话框: " + before.path);
      return ok != FALSE;
    }
    case kMenuRename: {
      // 重命名 = 只改显示名（不碰实体文件；D16 不含破坏性文件操作）
      //   走"注入即用"的夹具入口，另见 b5-test-core 对它目录/顺序的断言
      ApplyRename(idx, RenameTarget(idx));
      return true;
    }
    case kMenuRemoveRef: {
      ApplyRemoveReference(idx);
      return true;
    }
    default:
      Log::Warn(L"B5 菜单：未知菜单项 id=" + std::to_wstring(id));
      return false;
  }
}

}  // namespace mf
