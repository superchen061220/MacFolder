// MacFolder · ui/FolderWindowB5.cpp
// B5（2026-10-17）· 拖放 / 内部排序 / 条目菜单 / 撤销 / 落盘 —— FolderWindow 的 B5 部分。
//
// 为什么单独一个文件而不是继续往 FolderWindow.cpp 里塞：
//   那个文件已 ~1500 行（窗口生命周期 + 动画 + 命中 + 鼠标 + 捕获，D24–D56 每轮都在改），
//   B5 是另一条关注点（数据变更契约）。分开后"每次写数据都必须落盘 + 记撤销"这条纪律
//   在一个文件里就能通读。
//
// 三条纪律（B5 的核心约束，后面每个函数都照它写）：
//   ① 通常由 ApplyModelAndPersist() 落盘。移除引用涉及文件改名，先提交配置再改模型和文件。
//      不允许"改了界面但忘了落盘"（A11/A15 的"落盘正确"就是靠这条）。
//   ② **线程不碰窗口状态**：复制在别的线程做，但**只往队列里放结果**；
//      UI 线程收到完成消息或退出前统一取结果。
//   ③ **effect 只认目标回报**（§7.9.1 第 1 条），不按我们的意图推断。

#include <shlobj_core.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <strsafe.h>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#include "b5/DropCopyService.h"
#include "b5/ItemStorage.h"
#include "b5/OleDrop.h"
#include "b5/UndoStack.h"
#include "config/ConfigStore.h"
#include "common/Log.h"
#include "common/Util.h"
#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"

namespace mf {

void FolderWindow::SetPersistHook(FolderConfigFn folder, PersistFn save) {
  *storage_ = {std::move(folder), std::move(save)};
}

size_t FolderWindow::undoDepth() const { return undo_->depth(); }

#ifdef MF_WITH_PROBES
void FolderWindow::undoStackClearForTest() { undo_->Clear(); }

void FolderWindow::DropProgressForTest(std::function<void(const std::atomic_bool&)> hook) {
  copies_->OnProgressForTest(std::move(hook));
}

void FolderWindow::BeforeDropPostForTest(std::function<void()> hook) {
  copies_->BeforePostForTest(std::move(hook));
}
#endif

namespace {

// ---------------------------------------------------------------------------
// b5::DropHost 的桥：把纯虚回调转到 FolderWindow 的**具名**成员上。
//   让窗口头文件只需前向声明 DropHost 和 DropTarget。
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
  void OnDropHover(POINT pt, const b5::DropTargetInfo& info, bool accepted) override {
    w_->OnDropHover(pt, info, accepted);
  }
  void OnDropLeave() override { w_->OnDropLeave(); }
  bool OnInternalTransfer(const std::wstring& sourcePath, bool ownedCopy, int idx,
                          bool* crossVolumeFallbackCopy) override {
    return w_->AcceptInternalTransfer(sourcePath, ownedCopy, idx, crossVolumeFallbackCopy);
  }

 private:
  FolderWindow* w_ = nullptr;
};

std::wstring NormalizePathKey(const std::wstring& path) {
  if (path.empty()) return {};
  std::wstring s = path;
  for (auto& ch : s) {
    if (ch == L'/') ch = L'\\';
  }
  while (s.size() > 3 && s.back() == L'\\') s.pop_back();
  CharLowerBuffW(s.data(), (DWORD)s.size());
  return s;
}

bool FilesHaveIdenticalContent(const std::wstring& a, const std::wstring& b) {
  constexpr LONGLONG kMaxCompareBytes = 16LL * 1024 * 1024;
  HANDLE ha = CreateFileW(a.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (ha == INVALID_HANDLE_VALUE) return false;
  HANDLE hb = CreateFileW(b.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (hb == INVALID_HANDLE_VALUE) {
    CloseHandle(ha);
    return false;
  }
  LARGE_INTEGER sa{}, sb{};
  bool same = false;
  if (GetFileSizeEx(ha, &sa) && GetFileSizeEx(hb, &sb) &&
      sa.QuadPart == sb.QuadPart && sa.QuadPart >= 0 && sa.QuadPart <= kMaxCompareBytes) {
    std::vector<BYTE> ba(8192), bb(8192);
    same = true;
    LONGLONG remain = sa.QuadPart;
    while (remain > 0) {
      const DWORD chunk = (DWORD)(remain > 8192 ? 8192 : remain);
      DWORD ra = 0, rb = 0;
      if (!ReadFile(ha, ba.data(), chunk, &ra, nullptr) ||
          !ReadFile(hb, bb.data(), chunk, &rb, nullptr) ||
          ra != chunk || rb != chunk || std::memcmp(ba.data(), bb.data(), chunk) != 0) {
        same = false;
        break;
      }
      remain -= chunk;
    }
  }
  CloseHandle(hb);
  CloseHandle(ha);
  return same;
}

// 2026-10-25（P1 修复）：桥改成 FolderWindow 成员（dropBridge_），不再有进程级单例。
//   旧实现 g_bridgeForWindow 在第二个文件夹注册时被覆盖，销毁任意窗口又会 delete
//   最后一个窗口的桥 —— 多文件夹下是 UAF + 泄漏。见 known-issues/本轮审查。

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
  // 启动时以载入顺序为基线，后续拖入按接收次序继续编号。复制改路径不改编号。
  for (auto& item : model_) item.itemId = nextItemId_++;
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

// 可回滚的操作传入旧模型。文件已移动或复制时保留新配置，供下次保存重试。
bool FolderWindow::ApplyModelAndPersist(const std::wstring& why, std::vector<b5::Item>* previous) {
  using Failure = b5::ItemStorage::Failure;
  const bool saved = storage_->Commit(model_, previous ? Failure::Rollback : Failure::RetryLater);
  if (!saved) {
    if (previous) model_ = std::move(*previous);
    Log::Error(L"B5 落盘失败: " + why);
    ShowFeedback(previous ? L"保存失败，操作已撤销" : L"文件已变更，配置未保存，将在下次保存时重试",
                 rect(), kFeedbackHoldFailMs);
  }
  RebuildRenderItemsFromModel();
  return saved;
}

int FolderWindow::FindItemId(uint64_t id) const {
  for (size_t i = 0; i < model_.size(); ++i)
    if (model_[i].itemId == id) return (int)i;
  return -1;
}
int FolderWindow::CellToItemIndex(int cell) const {
  if (cell < 0) return -1;
  // ⚠⚠ 2026-11-01 修复（第 2 页起整体错位）：`layout_.itemsOnPage` 是**本页实际条目数**
  //   （最后一页会小于容量，例如 12 项 / 3×3 ⇒ 第 2 页只有 3），不是"每页容量"。
  //   修前用它算 pageBase ⇒ 第 2 页的格号被映射到 `1*3+cell`（应为 `1*9+cell`），
  //   于是"点第 2 页第 1 格"启动的是第 1 页的第 4 项、菜单/拖动也作用在错误条目上。
  //   第 1 页时两者相等（itemsOnPage == perPage），所以 9 宫格"一页装得下"的用例全绿 ——
  //   bug 就这样活过了所有既有断言。容量只认 `layout_.perPage`（= cols*rows）。
  const int perPage = (int)layout_.perPage;
  if (perPage <= 0) return -1;
  const int idx = currentPage_ * perPage + cell;
  // ⚠ 边界用**两边的较大者**（实测踩到）：B4 的探针走 `SetItems()`，只填 items_ 而不碰 model_；
  //   若这里只比 model_.size()，凡是"没用 SetModel"的窗口（包括既有 236 条断言里的键盘段落）
  //   都会被判越界 → LaunchCell 直接返回 false → lastActivatedCell 恒 -1。
  //   B5 的写路径仍然以 model_ 为准（CellToItemIndex 的结果只用于取条目），
  //   所以这样放宽不会让 B5 写到一个不存在的条目上（model_ 那边各自有下标检查）。
  const size_t n = (std::max)(model_.size(), items_.size());
  if (idx < 0 || (size_t)idx >= n) return -1;
  return idx;
}

std::wstring FolderWindow::DefaultOwnedRoot(const std::wstring& folderId) {
  return ConfigStore::DefaultRoot() + L"\\owned-" + (folderId.empty() ? L"g-01" : folderId);
}

// ===========================================================================
// 拖入（S3）
// ===========================================================================
b5::DropTargetInfo FolderWindow::QueryDropTargetInfo(POINT ptScreen, bool rightHalf) const {
  b5::DropTargetInfo info{};
  info.itemCount = (expanded_ && layout_.itemsOnPage > 0) ? layout_.itemsOnPage : (int)model_.size();
  int cell = -1;
  const HitPart part = HitTestPart(ptScreen, &cell);
  if (part == HitPart::IconTile) {
    info.isIconTile = true;
    info.itemCount = (int)model_.size();
    return info;
  }
  if (part == HitPart::Cell) {
    info.cell = cell;
    info.rightHalf = rightHalf;
    if (cell >= 0 && cell < layout_.cellCount) {
      const RECT& cr = layout_.cells[(size_t)cell];
      // 严格 > 格子中线才归右半区，保证格子正中心归左（兼容既有居中落点断言）
      info.rightHalf = (ptScreen.x > cr.left + (cr.right - cr.left) / 2);
    }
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
  // 2026-10-28（P1-3）：插入位现在是**可见**的（Renderer 会画一根指示条），
  //   而分层窗没有局部失效机制 —— 不重画就永远送不上屏（与 `hoverIndex_` 同一条纪律）。
  //   动画期不动：那一帧的 `layout` 是终态几何，画出来会与当前容器错位。
  if (hwnd_ && expanded_ && !anim_.running()) RelayoutAndRedraw();
}

void FolderWindow::CancelDragTimers() {
  if (hwnd_) {
    if (dropHoverExpandArmed_) KillTimer(hwnd_, folder_detail::kDropHoverExpandTimerId);
    if (dragEdgePageDir_ != 0) KillTimer(hwnd_, folder_detail::kDragEdgePageTimerId);
  }
  dropHoverExpandArmed_ = false;
  dragEdgePageDir_ = 0;
}

void FolderWindow::UpdateDragEdgePaging(POINT ptScreen, bool active) {
  if (!hwnd_ || !active || !expanded_ || layout_.pageCount <= 1 || anim_.running()) {
    if (hwnd_ && dragEdgePageDir_ != 0) KillTimer(hwnd_, folder_detail::kDragEdgePageTimerId);
    dragEdgePageDir_ = 0;
    return;
  }
  int dir = 0;
  if (PtInRect(&layout_.panel, ptScreen)) {
    const int edgePx = MulDiv(24, (int)dpi_, 96);
    if (ptScreen.x <= layout_.panel.left + edgePx && currentPage_ > 0) {
      dir = -1;
    } else if (ptScreen.x >= layout_.panel.right - edgePx && currentPage_ + 1 < layout_.pageCount) {
      dir = 1;
    }
  }
  if (dir == 0) {
    if (dragEdgePageDir_ != 0) {
      KillTimer(hwnd_, folder_detail::kDragEdgePageTimerId);
      dragEdgePageDir_ = 0;
    }
    return;
  }
  if (dir != dragEdgePageDir_) {
    dragEdgePageDir_ = dir;
    SetTimer(hwnd_, folder_detail::kDragEdgePageTimerId, folder_detail::kDragEdgePageMs, nullptr);
  }
}

void FolderWindow::OnDropHover(POINT ptScreen, const b5::DropTargetInfo& info, bool accepted) {
  // #6 折叠态悬停自动展开：合法拖入悬停在图标块上 500ms 自动展开
  if (hwnd_ && !expanded_ && accepted && info.isIconTile) {
    if (!dropHoverExpandArmed_) {
      dropHoverExpandArmed_ = true;
      SetTimer(hwnd_, folder_detail::kDropHoverExpandTimerId,
               folder_detail::kDropHoverExpandMs, nullptr);
    }
  } else if (dropHoverExpandArmed_) {
    if (hwnd_) KillTimer(hwnd_, folder_detail::kDropHoverExpandTimerId);
    dropHoverExpandArmed_ = false;
  }
  // #7 展开态边缘自动翻页
  UpdateDragEdgePaging(ptScreen, expanded_ && accepted);
}

void FolderWindow::OnDropLeave() {
  CancelDragTimers();
  if (autoExpandedByDrop_ && expanded_ && !fixedMode_) {
    autoExpandedByDrop_ = false;
    Log::Info(L"B5 拖入悬停离开 → 自动收起折叠态");
    SetExpanded(false);
  } else {
    autoExpandedByDrop_ = false;
  }
}

void FolderWindow::FireDropHoverExpand() {
  if (hwnd_) KillTimer(hwnd_, folder_detail::kDropHoverExpandTimerId);
  dropHoverExpandArmed_ = false;
  if (!expanded_ && !anim_.running()) {
    autoExpandedByDrop_ = true;
    Log::Info(L"B5 折叠态拖入悬停到期 → 自动展开");
    SetExpanded(true);
  }
}

void FolderWindow::FireDragEdgePage() {
  if (hwnd_) KillTimer(hwnd_, folder_detail::kDragEdgePageTimerId);
  const int dir = dragEdgePageDir_;
  dragEdgePageDir_ = 0;
  if (!expanded_ || dir == 0 || layout_.pageCount <= 1) return;
  const int next = currentPage_ + dir;
  if (next >= 0 && next < layout_.pageCount) {
    SetPage(next);
  }
}

void FolderWindow::ReclaimEvictedOwnedFiles(const std::vector<std::wstring>& incomingPaths) {
  if (ownedRoot_.empty()) return;
  auto isReferencedInModel = [&](const std::wstring& cand) {
    const std::wstring key = NormalizePathKey(cand);
    for (const auto& m : model_) {
      if (NormalizePathKey(m.path) == key || NormalizePathKey(m.sourcePath) == key) return true;
    }
    return false;
  };

  // 1) 清理本会话拖出 MOVE 后遗留在 owned 目录的未引用旧托管文件
  std::vector<std::wstring> keep;
  for (const auto& oldPath : evictedOwnedPaths_) {
    if (!b5::IsUnderRoot(oldPath, ownedRoot_)) continue;
    if (isReferencedInModel(oldPath)) continue;
    if (GetFileAttributesW(oldPath.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
    bool identicalToIncoming = false;
    for (const auto& inc : incomingPaths) {
      if (FilesHaveIdenticalContent(inc, oldPath)) {
        identicalToIncoming = true;
        break;
      }
    }
    if (identicalToIncoming && DeleteFileW(oldPath.c_str())) {
      Log::Info(L"B5 拖入回收同内容拖出残留: " + oldPath);
      continue;
    }
    if (backups_) {
      const std::wstring bak = backups_->Backup(oldPath);
      if (!bak.empty()) {
        Log::Info(L"B5 拖入归档拖出残留: " + oldPath + L" → " + bak);
        continue;
      }
    }
    if (DeleteFileW(oldPath.c_str())) {
      Log::Info(L"B5 拖入清理拖出残留: " + oldPath);
      continue;
    }
    keep.push_back(oldPath);
  }
  evictedOwnedPaths_ = std::move(keep);

  // 2) 跨重启场景：若 owned 目录中已存在与本次拖入文件完全同内容的未引用同名残留，回收释放原文件名
  const bool hasSep = ownedRoot_.back() == L'\\' || ownedRoot_.back() == L'/';
  const std::wstring dir = hasSep ? ownedRoot_ : (ownedRoot_ + L"\\");
  for (const auto& inc : incomingPaths) {
    const std::wstring base = mf::FileNameOf(inc);
    if (base.empty()) continue;
    const std::wstring cand = dir + base;
    if (NormalizePathKey(cand) == NormalizePathKey(inc)) continue;
    if (isReferencedInModel(cand)) continue;
    const DWORD attr = GetFileAttributesW(cand.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
    if (FilesHaveIdenticalContent(inc, cand)) {
      if (DeleteFileW(cand.c_str())) {
        Log::Info(L"B5 拖入回收未引用同内容旧副本，释放原文件名: " + cand);
      }
    }
  }
}

bool FolderWindow::AcceptDropFiles(const std::vector<std::wstring>& paths, int insertionIndex) {
  CancelDragTimers();
  autoExpandedByDrop_ = false;
  if (paths.empty() || !copies_) return false;
  ReclaimEvictedOwnedFiles(paths);

  // #3 同源路径规范化去重表（检查现有非缺失条目及进行中的占位项）
  std::unordered_map<std::wstring, int> existingPaths;
  existingPaths.reserve(model_.size() * 2 + 4);
  for (size_t i = 0; i < model_.size(); ++i) {
    const auto& m = model_[i];
    if (!m.missing) {
      const auto k1 = NormalizePathKey(m.path);
      if (!k1.empty()) existingPaths.try_emplace(k1, (int)i);
      const auto k2 = NormalizePathKey(m.sourcePath);
      if (!k2.empty()) existingPaths.try_emplace(k2, (int)i);
    } else if (m.placeholderId != 0) {
      const auto kp = NormalizePathKey(m.sourcePath);
      if (!kp.empty()) existingPaths.try_emplace(kp, (int)i);
    }
  }
  std::unordered_set<std::wstring> batchSeen;
  int firstDupIdx = -1;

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
    const std::wstring key = NormalizePathKey(p);
    auto dupIt = existingPaths.find(key);
    if (dupIt != existingPaths.end()) {
      if (firstDupIdx < 0) firstDupIdx = dupIt->second;
      Log::Info(L"B5 拖入：已存在同源条目，跳过重复加入: " + p);
      continue;
    }
    if (!key.empty() && !batchSeen.insert(key).second) {
      Log::Info(L"B5 拖入：同批次重复路径，已去重: " + p);
      continue;
    }
    accepted.push_back(p);
  }
  if (accepted.empty()) {
    if (firstDupIdx >= 0) {
      if (layout_.perPage > 0) {
        const int targetPage = firstDupIdx / layout_.perPage;
        if (expanded_) SetPage(targetPage);
        else currentPage_ = targetPage;
      }
      ShowFeedback(L"该条目已在文件夹中", rect(), kFeedbackHoldOkMs);
    } else {
      Log::Warn(L"B5 拖入：没有任何可接受的条目");
    }
    return false;
  }

  // ---- A2：**先出占位条目**（≤300ms），复制在后台完成后替换 ----
  //   为什么不能同步复制完再建条目：几百 MB 的文档复制要数秒，那几秒里用户看不到任何反馈。
  //
  // ---- 2026-11-01 修复（跨页错位）：插入位是**页内缝隙号**，必须先换成全局下标 ----
  //   `QueryDropTargetInfo` 的 `cell` 来自当前页的 HitTestPart，`InsertionIndexFor` 因此
  //   返回 0..itemsOnPage；而 `model_` 是整表。修前在第 2 页及以后拖入，文件会被插到
  //   **第 1 页的对应位置**（用户看到"拖到这一格，条目跑到别处"）。
  //   换算口径与 `CellToItemIndex` / `CommitInternalDrag`**完全一致**：容量只认
  //   `layout_.perPage`（= cols×rows）。`itemsOnPage` 是**本页实际条目数**，最后一页会变小，
  //   拿它当容量会让 pageBase 落在错误位置（这正是本条修复前的形态）。
  const int perPage = (int)layout_.perPage;
  const int pageBase = (perPage > 0) ? currentPage_ * perPage : 0;
  int at = (insertionIndex < 0) ? (int)model_.size() : pageBase + insertionIndex;
  if (at > (int)model_.size()) at = (int)model_.size();
  if (at < 0) at = (int)model_.size();
  // 观测量：插入位的换算必须可核对（跨页错位是"看起来插进去了、位置不对"的静默缺陷）
  Log::Info(L"B5 拖入插入位: 页内=" + std::to_wstring(insertionIndex) + L" perPage=" +
            std::to_wstring(perPage) + L" page=" + std::to_wstring(currentPage_) +
            L" → 全局=" + std::to_wstring(at) + L"（表长 " + std::to_wstring(model_.size()) + L"）");
  const int firstInserted = at;
  std::vector<uint64_t> placeholderIds;
  for (const auto& p : accepted) {
    b5::Item ph;
    ph.path = p;           // 占位期间先指向源，图标能立刻出来
    ph.sourcePath = p;
    ph.missing = true;     // 占位：复制完成前不解锁"移除引用"的删文件逻辑
    ph.itemId = nextItemId_++;
    ph.placeholderId = ph.itemId;
    const uint64_t id = ph.placeholderId;
    int dest = at;
    if (dest > (int)model_.size()) dest = (int)model_.size();
    model_.insert(model_.begin() + dest, std::move(ph));
    placeholderIds.push_back(id);
    ++at;
  }
  RebuildRenderItemsFromModel();

  if (!copies_ || !copies_->Start(accepted, placeholderIds, ownedRoot_)) {
    std::erase_if(model_, [&](const b5::Item& item) {
      return item.placeholderId && std::find(placeholderIds.begin(), placeholderIds.end(),
                                             item.placeholderId) != placeholderIds.end();
    });
    RebuildRenderItemsFromModel();
    Log::Error(L"B5 拖入：后台复制线程创建失败");
    ShowFeedback(L"无法启动复制，请重新拖入", rect(), kFeedbackHoldFailMs);
    return false;
  }
  // 拖到收起块或空白处会追加到整表末尾。第一项落在别页时让用户能直接看到它。
  if (layout_.perPage > 0) {
    const int targetPage = firstInserted / layout_.perPage;
    if (expanded_) SetPage(targetPage);
    else currentPage_ = targetPage;  // 保持收起，下次展开时使用该页
  }
  return true;
}

bool FolderWindow::AcceptInternalTransfer(const std::wstring& sourcePath, bool ownedCopy,
                                          int insertionIndex, bool* crossVolumeFallbackCopy) {
  CancelDragTimers();
  autoExpandedByDrop_ = false;
  if (crossVolumeFallbackCopy) *crossVolumeFallbackCopy = false;
  if (sourcePath.empty()) return false;
  const DWORD attr = GetFileAttributesW(sourcePath.c_str());
  if (attr == INVALID_FILE_ATTRIBUTES) {
    Log::Warn(L"B5 跨文件夹转移：源文件不存在: " + sourcePath);
    return false;
  }

  const int perPage = (int)layout_.perPage;
  const int pageBase = (perPage > 0) ? currentPage_ * perPage : 0;
  int at = (insertionIndex < 0) ? (int)model_.size() : pageBase + insertionIndex;
  if (at > (int)model_.size()) at = (int)model_.size();
  if (at < 0) at = (int)model_.size();

  if (!ownedCopy) {
    // 非托管引用（如 .exe）：若目标文件夹已有同源引用，直接定位并返回 true 让源端移除完成合并
    const std::wstring key = NormalizePathKey(sourcePath);
    for (size_t i = 0; i < model_.size(); ++i) {
      if (!model_[i].missing &&
          (NormalizePathKey(model_[i].path) == key || NormalizePathKey(model_[i].sourcePath) == key)) {
        if (layout_.perPage > 0) {
          const int tp = (int)i / layout_.perPage;
          if (expanded_) SetPage(tp);
          else currentPage_ = tp;
        }
        Log::Info(L"B5 跨文件夹转移：目标已有同源引用，合并并移除源条目: " + sourcePath);
        return true;
      }
    }
    b5::Item item;
    item.path = sourcePath;
    item.sourcePath = sourcePath;
    item.ownedCopy = false;
    item.missing = false;
    item.itemId = nextItemId_++;
    auto previous = model_;
    model_.insert(model_.begin() + at, std::move(item));
    if (!ApplyModelAndPersist(L"跨文件夹转入引用", &previous)) return false;
    if (layout_.perPage > 0) {
      const int tp = at / layout_.perPage;
      if (expanded_) SetPage(tp);
      else currentPage_ = tp;
    }
    return true;
  }

  if (ownedRoot_.empty()) return false;
  SHCreateDirectoryExW(nullptr, ownedRoot_.c_str(), nullptr);
  std::vector<std::wstring> taken;
  taken.reserve(model_.size() + 8);
  for (const auto& m : model_) {
    if (!m.path.empty()) taken.push_back(m.path);
  }
  std::wstring destPath;
  bool movedFile = false;
  bool fallbackCopy = false;
  for (int attempt = 0; attempt < 64; ++attempt) {
    const std::wstring cand = b5::PlanOwnedCopyPath(ownedRoot_, sourcePath, taken);
    if (cand.empty()) return false;
    // 同卷无覆盖移动（绝不传 MOVEFILE_REPLACE_EXISTING）
    if (MoveFileExW(sourcePath.c_str(), cand.c_str(), 0)) {
      destPath = cand;
      movedFile = true;
      break;
    }
    const DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS) {
      taken.push_back(cand);
      continue;
    }
    // 跨卷或移动失败时回退无覆盖复制
    if (CopyFileW(sourcePath.c_str(), cand.c_str(), TRUE)) {
      destPath = cand;
      fallbackCopy = true;
      break;
    }
    const DWORD copyErr = GetLastError();
    if (copyErr == ERROR_FILE_EXISTS || copyErr == ERROR_ALREADY_EXISTS) {
      taken.push_back(cand);
      continue;
    }
    Log::Error(L"B5 跨文件夹转移：移动/复制托管文件失败: " + sourcePath);
    return false;
  }
  if (destPath.empty()) return false;

  b5::Item item;
  item.path = destPath;
  item.sourcePath = destPath;
  item.ownedCopy = true;
  item.missing = false;
  item.itemId = nextItemId_++;
  auto previous = model_;
  model_.insert(model_.begin() + at, std::move(item));
  if (!ApplyModelAndPersist(L"跨文件夹转入", &previous)) {
    if (movedFile) {
      MoveFileExW(destPath.c_str(), sourcePath.c_str(), 0);
    } else if (fallbackCopy) {
      DeleteFileW(destPath.c_str());
    }
    return false;
  }
  if (crossVolumeFallbackCopy) *crossVolumeFallbackCopy = fallbackCopy;
  if (layout_.perPage > 0) {
    const int tp = at / layout_.perPage;
    if (expanded_) SetPage(tp);
    else currentPage_ = tp;
  }
  Log::Info(L"B5 跨文件夹转入成功: " + destPath);
  return true;
}

size_t FolderWindow::UnfinishedDrops() const {
  return std::count_if(model_.begin(), model_.end(), [](const auto& it) { return it.placeholderId != 0; });
}

void FolderWindow::FinishDropCopies(ULONGLONG deadline) {
  auto copies = std::move(copies_);
  if (!copies) return;
  if (copies->Finish(deadline, model_, ownedRoot_)) ApplyModelAndPersist(L"拖入完成");
  if (std::erase_if(model_, [](const auto& item) { return item.placeholderId != 0; })) {
    Log::Warn(L"B5 退出取消未完成的导入，保留源文件");
    RebuildRenderItemsFromModel();
  }
  ReclaimEvictedOwnedFiles();
}

void FolderWindow::PumpDropCompletions() {
  std::vector<std::wstring> failed;
  if (copies_ && copies_->Drain(model_, ownedRoot_, &failed)) {
    ApplyModelAndPersist(L"拖入完成");
    if (!failed.empty()) {
      const auto count = failed.size() > 1 ? L"等 " + std::to_wstring(failed.size()) + L" 个文件" : L"";
      ShowFeedback(L"导入失败：" + failed.front() + count, rect(), kFeedbackHoldFailMs);
    }
  }
}

int FolderWindow::pendingDropCopies() const {
  return copies_ ? copies_->Pending() : 0;
}

bool FolderWindow::RegisterDropTarget(std::wstring* err) {
  if (dropTarget_) return true;
  if (!hwnd_) {
    if (err) *err = L"窗口尚未创建";
    return false;
  }
  // 桥随窗口走：多文件夹时每个 DropTarget 的 host_ 必须指向自己的桥。
  dropBridge_ = std::make_unique<FolderDropBridge>(this);
  dropTarget_ = new b5::DropTarget(dropBridge_.get(), hwnd_);
  if (!dropTarget_->Register(err)) {
    dropTarget_->Release();
    dropTarget_ = nullptr;
    dropBridge_.reset();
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
  dropBridge_.reset();   // 只释放**本窗口**的桥
}

// ===========================================================================
// 启动（S5 附带 · 设计-v6 §7.4）：键盘 1-9 / Enter 的**唯一实现**
// ===========================================================================
bool FolderWindow::LaunchCell(int cell, bool admin) {
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return false;
  // ---- 条目来源：B5 模型优先；没有模型（B4 的 SetItems 路径）时用 B4 的条目 ----
  //   为什么两者都要支持：B5 引入 model_ 之后，既有探针仍在用 SetItems 建窗口；
  //   若这里只读 model_，那 236 条断言里的键盘段落会全部退化成"没启动"（实测报红 4 条）。
  const b5::Item* it = ((size_t)idx < model_.size()) ? &model_[(size_t)idx] : nullptr;
  const std::wstring path = it ? it->path : items_[(size_t)idx].entryPath;
  const bool missing = it ? it->missing : items_[(size_t)idx].missing;

  // ⚠ 必须**无条件**先记这两项（哪怕马上判失效返回 false）：
  //   它们是"最后一次启动意图"的观测点。B5 改接真启动时漏了这一步，test-widget 的
  //   4 条键盘断言当场报红（before=-1 after=-1）—— 那是**正确的报红**：产品确实没再记录。
  //   而且"失败也要记"是对的语义：用户按了 4，日志就该显示他想启动第 4 项。
  lastActivated_ = cell;          // B4 的既有钩子：保留"最近按下的格号"
  lastLaunchedGlobal_ = idx;      // B5：全局下标（跨页时与格号不同，断言要用它）
  if (missing) {
    // A7：失效条目点/按了不该静默 —— 明确说"目标已丢失"，并把清理入口指出来
    Log::Warn(L"B5 启动：条目目标已丢失，未启动: " + path);
    // ---- B7b-3c（2026-10-28）：从"只写日志"升级为**可见反馈** ----
    //   用户 2026-10-27 的原话是"点了没反应"：失效条目此前只落一行日志，
    //   而面板上它只是一块淡一点的图标（`.42` 透明度 + 小徽标），很容易被当成正常条目。
    RECT anchor{};
    if (!CellRectScreen(cell, &anchor)) anchor = rect();
    ShowFeedback(L"目标已不在：" + DisplayNameForIndex(idx), anchor, kFeedbackHoldFailMs);
    return false;
  }
  if (!launch_) {
    Log::Info(L"B5 启动（未装启动钩子，只记录）: " + path);
    return true;
  }
  b5::Item fallback;
  fallback.path = path;
  const bool ok = launch_(it ? *it : fallback, admin);
  Log::Info(std::wstring(ok ? L"B5 启动成功: " : L"B5 启动失败: ") + path);
  // ---- B7b-3c：成功/失败都给一条短提示 ----
  //   失败 2.4s（要读得完"启动失败"这四个字 + 为什么），成功 1.2s（只要"看见过"）。
  //   为什么成功也要给：慢启动的程序（Electron/UWP 转制）双击后 1~3s 才出窗口，
  //   这段时间里"启动成功"与"点了没生效"在用户眼里是一样的。
  {
    RECT anchor{};
    if (!CellRectScreen(cell, &anchor)) anchor = rect();
    const std::wstring name = DisplayNameForIndex(idx);
    ShowFeedback(ok ? (L"已启动：" + name) : (L"启动失败：" + name), anchor,
                 ok ? kFeedbackHoldOkMs : kFeedbackHoldFailMs);
  }
  return ok;
}

// ===========================================================================
// 内部拖动排序（S2 · A11 的"面板内排序"那一半）
// ===========================================================================
int FolderWindow::InsertionIndexForPoint(POINT ptScreen) const {
  b5::DropTargetInfo info = QueryDropTargetInfo(ptScreen, false);
  if (!b5::AcceptsDrop(info)) return -1;
  return b5::InsertionIndexFor(info, info.rightHalf);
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

bool FolderWindow::ApplyRename(int idx, const std::wstring& newName) {
  if (idx < 0 || idx >= (int)model_.size() || model_[idx].placeholderId) return false;
  auto previous = model_;
  b5::RenameRecord rec;
  rec.before.item = model_[(size_t)idx];
  rec.before.index = idx;
  rec.newDisplay = newName;
  model_[(size_t)idx].display = newName;
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Rename;
  ur.rename = std::move(rec);
  ur.label = L"重命名";
  if (!ApplyModelAndPersist(L"重命名 → " + newName, &previous)) return false;
  undo_->Push(std::move(ur));
  return true;
}

bool FolderWindow::ApplyRemoveReference(int idx) {
  if (idx < 0 || idx >= (int)model_.size()) return false;
  b5::RemoveRecord rec;
  rec.removed.item = model_[(size_t)idx];
  rec.removed.index = idx;
  // N-02：先保存候选列表。失败时还原内存配置，否则退出保存会再次提交这次移除。
  // 模型、撤销栈和文件此时均未改动，不需要依赖可能再度失败的文件改名来回滚。
  auto next = model_;
  next.erase(next.begin() + idx);
  if (!storage_->Commit(next, b5::ItemStorage::Failure::Rollback)) {
    Log::Error(L"B5 移除引用失败：配置未保存，条目和文件保持原样");
    return false;
  }
  // §7.3：只移动我们管理的副本，外部文件只删引用。
  if (model_[(size_t)idx].ownedCopy && b5::IsUnderRoot(model_[(size_t)idx].path, ownedRoot_)) {
    rec.ownedCopyPath = model_[(size_t)idx].path;
    // 同目录改名，撤销时可直接移回。
    rec.ownedBackupPath = backups_->Backup(rec.ownedCopyPath);
    rec.ownedDeleted = !rec.ownedBackupPath.empty();
    if (!rec.ownedDeleted) {
      Log::Warn(std::wstring(L"B5 移除引用：未能为 owned 副本建立备份，本次只删引用: ") +
                LastErrorText() + L"  " + rec.ownedCopyPath);
    }
  }
  model_ = std::move(next);
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Remove;
  ur.remove = std::move(rec);
  ur.label = L"移除引用";
  undo_->Push(std::move(ur));
  RebuildRenderItemsFromModel();
  return true;
}


// ===========================================================================
// 撤销（S7 · F6 / D17 / A14）
// ===========================================================================
bool FolderWindow::Undo() {
  b5::UndoRecord rec;
  if (!undo_->Peek(&rec)) {
    Log::Info(L"B5 撤销：栈为空，无操作可撤销");
    return false;
  }
  b5::UndoPlan plan;
  switch (rec.kind) {
    case b5::UndoKind::Reorder:
      plan = b5::PlanReorderUndo(rec.reorder, model_);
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
      // 2026-10-28（P1-4）：未知 kind（枚举扩展/内存被踩）**绝不能**落到下面的
      //   `model_ = std::move(plan.itemsAfter)` —— 那会把 itemsAfter 换成一个默认构造的
      //   空表 ⇒ 一次 Ctrl+Z 清空用户整个文件夹并**落盘**。这里跳过该条记录。
      Log::Error(L"B5 撤销：未知的撤销记录类型 " +
                 std::to_wstring((int)rec.kind) + L"，已丢弃该记录（面板未改动）");
      undo_->CommitPop();
      return false;
  }

  // 先做文件动作（失败就不弹栈，用户还能再试 —— 见 UndoStack::Peek 的注释）
  bool fileOk = true;
  bool backupMissing = false;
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
  if (fileOk && plan.restoreOwnedCopy) {
    const auto result = backups_->Restore(plan.restoreCopyFrom, plan.restoreCopyTo);
    if (result == b5::UndoBackups::RestoreResult::Retry) {
      lastUndoMessage_ = GetFileAttributesW(plan.restoreCopyTo.c_str()) != INVALID_FILE_ATTRIBUTES
                             ? L"撤销未完成：原路径已被占用，请移走占用文件后重试"
                             : L"撤销未完成，请解除文件占用或检查权限后重试";
      ShowFeedback(lastUndoMessage_, rect(), kFeedbackHoldFailMs);
      return false;
    }
    backupMissing = result == b5::UndoBackups::RestoreResult::Missing;
    if (backupMissing) Log::Warn(L"B5 撤销：备份已丢失，只恢复条目引用");
  }
  if (!fileOk) {
    Log::Error(L"B5 撤销：文件动作失败，本轮不弹栈（可重试）");
    return false;
  }

  // 再应用条目表
  auto previous = std::move(model_);
  model_ = std::move(plan.itemsAfter);
  // 2026-10-28（P0-1）：撤销把条目**加回来**之后必须重新探一次"文件还在不在"。
  //   为什么：撤销「拖出（移动）」时 `DoDragDrop` 不回报落点 ⇒ `destPath` 恒空
  //   ⇒ 走 `DestGone` 分支只还原引用，而文件其实已被用户搬走。不复探的话条目以
  //   `missing=false` 的"健康"外观回来，点它启动失败、且只在日志里留一行。
  //   `RefreshMissing` 内部对网络路径不做同步探测，代价可控（≤9×GetFileAttributes）。
  b5::RefreshMissing(&model_);
  const bool fileChanged = plan.deleteDestFile || plan.moveDestBack || (plan.restoreOwnedCopy && !backupMissing);
  const bool saved = ApplyModelAndPersist(std::wstring(L"撤销") + b5::UndoKindName(rec.kind),
                                          fileChanged ? nullptr : &previous);
  if (saved || fileChanged) undo_->CommitPop();
  if (!saved) {
    lastUndoMessage_ = fileChanged ? L"文件已恢复，配置未保存" : L"保存失败，请重试撤销";
    return false;
  }
  // P2-C：提示文案必须与真实结果一致（旧写法在这里仍然报"恢复条目与 owned 副本"）
  const std::wstring undoMsg =
      backupMissing ? L"已撤销：条目已恢复，但副本已丢失，请重新拖入该文件" : plan.message;
  Log::Info(L"B5 撤销完成: " + undoMsg);
  lastUndoMessage_ = undoMsg;
  return true;
}

// ===========================================================================
// 拖出（S4 · A11 的另一半）
// ===========================================================================
void FolderWindow::ClearPendingLaunch() {
  pendingLaunchCell_ = -1;
  pendingLaunchPage_ = -1;
  pendingLaunchItemId_ = 0;
  pendingLaunchHasItemId_ = false;
  pendingLaunchAdmin_ = false;
  pendingLaunchReleased_ = false;
}

bool FolderWindow::FlushPendingLaunch() {
  const int cell = pendingLaunchCell_;
  const int page = pendingLaunchPage_;
  const uint64_t itemId = pendingLaunchItemId_;
  const bool hasItemId = pendingLaunchHasItemId_;
  const bool admin = pendingLaunchAdmin_;
  ClearPendingLaunch();
  if (cell < 0 || !expanded_ || currentPage_ != page) return false;
  const int globalIdx = CellToItemIndex(cell);
  if (globalIdx < 0) return false;
  if (hasItemId &&
      ((size_t)globalIdx >= model_.size() || model_[(size_t)globalIdx].itemId != itemId)) {
    Log::Info(L"KI-231①: 排队期间条目身份已变化 → 取消启动（格 #" + std::to_wstring(cell) + L"）");
    return false;
  }
  Log::Info(L"KI-231①: 执行排队的点击（格 #" + std::to_wstring(cell) + L"）");
  ++growClickFlushCount_;
  LaunchCell(cell, admin);
  return true;
}

bool FolderWindow::StartDragOut(int cell) {
  const int idx = CellToItemIndex(cell);
  return StartDragOutByIndex(idx, cell);
}

bool FolderWindow::StartDragOutByIndex(int idx, int reportCell) {
  if (idx < 0) return false;
  // ⚠ 2026-11-01：CellToItemIndex 按 `max(model_.size(), items_.size())` 放宽（为了 B4 的
  //   SetItems 路径），所以这里**必须**再查 model_ 上界 —— 否则只走 SetItems 的窗口
  //   （全部 widget 探针）按到条目就会越界读 model_。同一文件 InvokeMenuItem 早就这么做了。
  if ((size_t)idx >= model_.size()) {
    Log::Warn(L"B5 拖出：该窗口没有 B5 条目模型（下标 " + std::to_wstring(idx) + L"）");
    return false;
  }
  const b5::Item it = model_[(size_t)idx];
  // #2 拦截复制中占位项或已失效条目外拖
  if (it.placeholderId != 0 || it.missing) {
    Log::Info(L"B5 拖出：占位或已失效条目不可拖出: " + it.path);
    return false;
  }
  // ⚠ 设计-v6 §7.9.1 第 3 条：非 owned 条目（如 System32 里的程序）**只允许复制**，
  //   绝不能把系统文件从原处搬走。
  const DWORD allowed = b5::InitialEffectForDragOut(it.ownedCopy);
  Log::Info(L"B5 拖出开始: " + it.path + L"（允许 effect=" + std::to_wstring(allowed) + L"）");

  DWORD raw = DROPEFFECT_NONE;
  b5::DropEffect eff = b5::DropEffect::None;
  b5::DragOutContext ctx;
  ctx.sourceHwnd = hwnd_;
  ctx.sourceItemId = it.itemId;
  ctx.ownedCopy = it.ownedCopy;
  ctx.itemPath = it.path;
#ifdef MF_WITH_PROBES
  if (dragOutRunnerForTest_) {
    eff = dragOutRunnerForTest_({it.path}, allowed, &raw);
  } else
#endif
  {
    eff = b5::DoDragOut(hwnd_, {it.path}, allowed, &raw, &ctx);
  }

  // #5 同进程跨 MacFolder 转移：目标窗口已原子落盘接管，源窗口直接移除并落盘
  if (ctx.transferredInProcess) {
    const int current = FindItemId(it.itemId);
    if (current < 0) return false;
    model_.erase(model_.begin() + current);
    const bool saved = ApplyModelAndPersist(L"跨文件夹转出 → 源条目同步移除");
    if (ctx.crossVolumeFallbackCopy && it.ownedCopy && b5::IsUnderRoot(it.path, ownedRoot_)) {
      DeleteFileW(it.path.c_str());
    }
    if (dragOutFinished_) dragOutFinished_(reportCell, b5::DropEffect::Move);
    return saved;
  }

  if (eff == b5::DropEffect::None) {
    Log::Info(L"B5 拖出：未完成（用户取消或目标拒收）");
    return false;
  }

  // §7.9.1 第 3 条：move ⇒ 条目**同步移除**；copy/link ⇒ 条目与 owned 副本都保留
  if (b5::ShouldRemoveItemAfterDragOut(eff)) {
    const int current = FindItemId(it.itemId);
    if (current < 0) return false;
    if (it.ownedCopy && b5::IsUnderRoot(it.path, ownedRoot_)) {
      evictedOwnedPaths_.push_back(it.path);
    }
    b5::DragOutRecord rec;
    rec.itemPath = it.path;
    rec.ownedCopyPath = it.ownedCopy ? it.path : std::wstring();
    // destPath：DoDragDrop 不回报落点路径。本版如实留空并在文案里说明 —— 不编一个"看起来对"的路径
    rec.destPath.clear();
    rec.effect = eff;
    rec.itemRemoved = true;
    rec.removed.item = it;
    rec.removed.index = current;
    model_.erase(model_.begin() + current);
    b5::UndoRecord ur;
    ur.kind = b5::UndoKind::DragOut;
    ur.dragOut = std::move(rec);
    ur.label = L"拖出（移动）";
    undo_->Push(std::move(ur));
    return ApplyModelAndPersist(L"拖出移动 → 条目同步移除");
  } else {
    // copy/link：什么都不改（条目保留、owned 副本保留）。
    //
    // ---- 2026-11-01 修复：落点未知时**不再压栈** ----
    //   `DoDragDrop` 不回报落点 ⇒ `rec.destPath` 恒空。压栈后撤销会走
    //   `PlanDragOutUndo(destExists=false)` 的 DestGone 分支，提示
    //   "原目标已不在，只恢复了面板引用（文件需重新拖入）"—— 而在 copy 语义下
    //   文件根本没动过、条目也一直在：这句提示与事实相反，且记录被弹掉、无法再试
    //   （违反 `UndoStack.h` 的"失败就不弹栈"契约）。
    //   既然这条记录**没有任何可执行动作**（删不掉副本、也搬不回来），就不该进栈 ——
    //   撤销链上不留假动作。真正的"取消复制"需要落点路径，属另一项能力（DoDragDrop
    //   不提供），不在本轮伪造。
    Log::Info(L"B5 拖出完成（复制/链接语义）：条目与 owned 副本都保留；"
              L"落点未知 ⇒ 不记撤销（无任何可反做的动作）");
    Log::Info(L"B5 拖出提示: " + b5::DragOutToast(eff, L"目标位置"));
  }
  if (dragOutFinished_) dragOutFinished_(reportCell, eff);
  return true;
}



bool FolderWindow::BeginInternalDrag(int cell, const POINT* startScreen) {
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return false;
  idrag_.active = true;
  idrag_.from = idx;
  if ((size_t)idx < model_.size()) {
    idrag_.fromItemId = model_[(size_t)idx].itemId;
    idrag_.hasItemId = true;
  } else {
    idrag_.fromItemId = 0;
    idrag_.hasItemId = false;
  }
  idrag_.moved = false;
  idrag_.threshold = (std::max)((int)GetSystemMetrics(SM_CXDRAG), (int)GetSystemMetrics(SM_CYDRAG));
  if (startScreen) {
    idrag_.start = *startScreen;
  } else {
    GetCursorPos(&idrag_.start);   // 读光标不是注入输入（附录 C 禁的是 SendInput 一类）
  }
  idrag_.cursorScreen = idrag_.start;
  if (hwnd_) SyncCapture();
  Log::Info(L"B5 内部拖动候选：条目 #" + std::to_wstring(idx));
  return true;
}

void FolderWindow::UpdateInternalDrag(POINT ptScreen) {
  if (!idrag_.active) return;
  idrag_.cursorScreen = ptScreen;
  if (!idrag_.moved) {
    if (std::abs(ptScreen.x - idrag_.start.x) <= idrag_.threshold &&
        std::abs(ptScreen.y - idrag_.start.y) <= idrag_.threshold) {
      return;
    }
    idrag_.moved = true;
    Log::Info(L"B5 内部拖动开始");
  }
  UpdateDragEdgePaging(ptScreen, true);
  const int prevDrop = dropIndex_;
  const int ins = InsertionIndexForPoint(ptScreen);
  if (ins >= 0) SetDropHighlight(ins);
  // 若插入位未变但指针在移动，仍需重绘以平滑更新半透明跟随图标
  if (hwnd_ && expanded_ && !anim_.running() && dropIndex_ == prevDrop) {
    RelayoutAndRedraw();
  }
}

bool FolderWindow::HandoffInternalDragToDragOut(POINT ptScreen) {
  // B13-04：仅在真实鼠标移动交互中，超过拖动阈值且指针离开当前展开面板矩形时，
  // 结束内部拖动并转入 OLE 拖出（不干扰直接驱动 UpdateInternalDrag 的排序单测）。
  if (!idrag_.active || !idrag_.moved || !expanded_ || model_.empty()) return false;
  if (layout_.panel.right <= layout_.panel.left || layout_.panel.bottom <= layout_.panel.top) {
    return false;
  }
  if (PtInRect(&layout_.panel, ptScreen)) return false;

  const int currentIdx = idrag_.hasItemId ? FindItemId(idrag_.fromItemId) : idrag_.from;
  CancelDragTimers();
  idrag_.active = false;
  idrag_.moved = false;
  idrag_.from = -1;
  idrag_.fromItemId = 0;
  idrag_.hasItemId = false;
  const bool hadDrop = (dropIndex_ >= 0);
  SetDropHighlight(-1);
  if (pressIndex_ >= 0) {
    pressIndex_ = -1;
    RelayoutAndRedraw();
  } else if (!hadDrop && hwnd_ && expanded_ && !anim_.running()) {
    RelayoutAndRedraw();
  }
  // 释放内部拖动捕获，再进入 OLE DoDragDrop 模态拖放循环
  if (hwnd_) SyncCapture();
  if (currentIdx >= 0 && (size_t)currentIdx < model_.size()) {
    const int perPage = (int)layout_.perPage;
    const int pageBase = (perPage > 0) ? currentPage_ * perPage : 0;
    StartDragOutByIndex(currentIdx, currentIdx - pageBase);
  }
  if (hwnd_) SyncCapture();
  return true;
}

void FolderWindow::CancelInternalDrag() {
  if (!idrag_.active) return;
  const bool wasMoved = idrag_.moved;
  CancelDragTimers();
  idrag_.active = false;
  idrag_.moved = false;
  idrag_.from = -1;
  idrag_.fromItemId = 0;
  idrag_.hasItemId = false;
  const bool hadDrop = (dropIndex_ >= 0);
  SetDropHighlight(-1);
  if (wasMoved && !hadDrop && hwnd_ && expanded_ && !anim_.running()) {
    RelayoutAndRedraw();
  }
  if (hwnd_) SyncCapture();
  Log::Info(L"B5 内部拖动取消");
}

bool FolderWindow::CommitInternalDrag(POINT ptScreen) {
  if (!idrag_.active) return false;
  CancelDragTimers();
  int from = idrag_.from;
  const uint64_t fromItemId = idrag_.fromItemId;
  const bool hasItemId = idrag_.hasItemId;
  const bool moved = idrag_.moved;
  int to = InsertionIndexForPoint(ptScreen);
  idrag_.active = false;
  idrag_.moved = false;
  idrag_.from = -1;
  idrag_.fromItemId = 0;
  idrag_.hasItemId = false;
  const bool hadDrop = (dropIndex_ >= 0);
  SetDropHighlight(-1);
  if (hwnd_) SyncCapture();

  // 没过阈值 = 点击，不是拖动（与挂件本体拖动同一口径）
  if (!moved || from < 0 || to < 0) {
    if (moved && !hadDrop && hwnd_ && expanded_ && !anim_.running()) RelayoutAndRedraw();
    Log::Info(L"B5 内部拖动：未移动（按点击处理）");
    return false;
  }
  if (hasItemId) {
    from = FindItemId(fromItemId);
    if (from < 0) {
      if (!hadDrop && hwnd_ && expanded_ && !anim_.running()) RelayoutAndRedraw();
      Log::Info(L"B5 内部拖动：原条目已不存在，取消重排");
      return false;
    }
  }
  // 插入位是"缝隙编号"，而条目是全局下标 —— 必须把当前页内的缝隙换成全局下标
  //   2026-11-01：容量用 `layout_.perPage`（cols×rows），**不是** `itemsOnPage`
  //   （后者是"本页实际条目数"，最后一页会变小 ⇒ 第 2 页排序会算到错误位置）。
  const int perPage = (int)layout_.perPage;
  const int pageBase = (perPage > 0) ? currentPage_ * perPage : 0;
  const int toGlobal = pageBase + to;
  if (toGlobal == from || toGlobal == from + 1) {
    if (!hadDrop && hwnd_ && expanded_ && !anim_.running()) RelayoutAndRedraw();
    Log::Info(L"B5 内部拖动：落点即原位，无需改动");
    return false;
  }

  auto reordered = b5::MoveItem(model_, from, toGlobal);
  if (reordered.size() != model_.size()) {
    // 不该发生；真发生了宁可回滚也不要把条目弄丢（A11「零丢失」）
    Log::Error(L"B5 内部拖动：重排后条目数变化，已回滚");
    RebuildRenderItemsFromModel();
    return false;
  }
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Reorder;
  ur.reorder = b5::CaptureOrder(model_);
  auto previous = std::move(model_);
  model_ = std::move(reordered);
  ur.label = L"排序";
  if (!ApplyModelAndPersist(L"内部排序", &previous)) return false;
  undo_->Push(std::move(ur));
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
#ifdef MF_WITH_PROBES
  if (injectedMenuChoice_ != -2) {   // 夹具注入：不弹真实菜单
    if (GetCapture() == hwnd_ && hwnd_) ReleaseCapture();  // 模拟系统菜单接管捕获
    const int id = injectedMenuChoice_;
    injectedMenuChoice_ = -2;
    menuCell_ = cell;
    return id;
  }
#endif
  if (!hwnd_) return kMenuNone;
  menuCell_ = cell;

  HMENU menu = CreatePopupMenu();
  if (!menu) return kMenuNone;
  const auto& labels = MenuLabels();
  // 2026-11-01：格号 → 条目下标只算一次，并且**必须**带 model_ 上界检查：
  //   CellToItemIndex 会按 items_.size() 放宽（见其注释），只判 `idx >= 0` 就索引 model_
  //   在"只走 SetItems 的窗口"上是越界读。
  const int menuIdx = CellToItemIndex(cell);
  const bool hasModelItem = (menuIdx >= 0 && (size_t)menuIdx < model_.size());
  const bool itemMissing = hasModelItem && model_[(size_t)menuIdx].missing;
  for (size_t i = 0; i < labels.size(); ++i) {
    // 失效条目：只留"移除引用"与"属性"可用（灰显其余，而不是让用户点了没反应）
    bool enabled = true;
    if (itemMissing) {
      enabled = (idForIndex((int)i) == kMenuRemoveRef) || (idForIndex((int)i) == kMenuProperties);
    }
    if (hasModelItem && model_[menuIdx].placeholderId && idForIndex((int)i) == kMenuRemoveRef)
      enabled = false;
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

bool FolderWindow::InvokeMenuItem(int cell, int id, uint64_t targetId) {
  static const ClipboardOps systemClipboard{OpenClipboard, EmptyClipboard, SetClipboardData, CloseClipboard};
  return InvokeMenuItem(cell, id, systemClipboard, targetId);
}

bool FolderWindow::InvokeMenuItem(int cell, int id, const ClipboardOps& clipboard, uint64_t targetId) {
  const int idx = targetId ? FindItemId(targetId) : CellToItemIndex(cell);
  if (id == kMenuNone) return false;
  if (idx < 0) {
    Log::Warn(L"B5 菜单动作：条目下标无效");
    return false;
  }
  // 写动作（重命名 / 移除引用）要求这一格真的对应 model_ 里的一项；
  //   B4 的 SetItems 路径没有 model_ ⇒ 明确拒绝，而不是越界访问。
  const bool hasModelItem = (size_t)idx < model_.size();
  if (!hasModelItem && (id == kMenuRename || id == kMenuRemoveRef)) {
    Log::Warn(L"B5 菜单动作：该窗口没有 B5 条目模型，写动作不可用");
    return false;
  }
  b5::Item before;
  if (hasModelItem) {
    before = model_[(size_t)idx];
  } else if ((size_t)idx < items_.size()) {
    // 只读动作（打开目录 / 复制路径 / 属性 / 管理员运行）在 B4 路径上也能用
    before.path = items_[(size_t)idx].entryPath;
  } else {
    Log::Warn(L"B5 菜单动作：条目下标越界");
    return false;
  }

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
      // 逐调用检查返回值（X-06）：剪贴板被占用 / 分配失败 / SetClipboardData 失败都要如实报失败。
      //   SetClipboardData 失败时内存所有权仍归调用方 ⇒ 必须 GlobalFree，否则泄漏一个 HGLOBAL。
      if (!clipboard.open(hwnd_)) {
        Log::Warn(L"B5 复制路径：打开剪贴板失败（可能被其他进程占用）: " + before.path);
        return false;
      }
      const size_t bytes = (before.path.size() + 1) * sizeof(wchar_t);
      HGLOBAL g = clipboard.allocate(GMEM_MOVEABLE, bytes);
      bool copied = false;
      if (!g) {
        Log::Warn(L"B5 复制路径：GlobalAlloc 失败: " + mf::LastErrorText());
      } else {
        auto* p = (wchar_t*)GlobalLock(g);
        if (!p) {
          Log::Warn(L"B5 复制路径：GlobalLock 失败: " + mf::LastErrorText());
          GlobalFree(g);
        } else {
          memcpy(p, before.path.c_str(), bytes);
          GlobalUnlock(g);
          // 准备好新内容后才清空旧内容，分配和锁定失败不会破坏剪贴板。
          if (!clipboard.empty()) {
            Log::Warn(L"B5 复制路径：EmptyClipboard 失败: " + mf::LastErrorText());
            GlobalFree(g);
          } else if (clipboard.setData(CF_UNICODETEXT, g)) {
            copied = true;   // 成功后所有权移交系统，**不得**再 GlobalFree
          } else {
            Log::Warn(L"B5 复制路径：SetClipboardData 失败: " + mf::LastErrorText());
            GlobalFree(g);   // 失败 ⇒ 所有权仍归我们
          }
        }
      }
      clipboard.close();
      if (!copied) return false;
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
      return ApplyRename(idx, RenameTarget(idx));
    }
    case kMenuRemoveRef: {
      if (before.placeholderId) return false;
      if (!ApplyRemoveReference(idx)) {
        ShowFeedback(L"保存失败，条目未移除", rect(), kFeedbackHoldFailMs);
        return false;
      }
      return true;
    }
    default:
      Log::Warn(L"B5 菜单：未知菜单项 id=" + std::to_wstring(id));
      return false;
  }
}

// ---- 夹具：模拟拖出后的两种结果（copy / move），走产品同一条链 ----
//   与 StartDragOut 的后半段是**同一段逻辑**（条目处置 + 记撤销 + 落盘），
//   区别只在 effect 的来源：产品来自 DoDragDrop 的返回值，这里由夹具直接给。
#ifdef MF_WITH_PROBES
void FolderWindow::simulateDragOutMoveForTest(int cell, const std::wstring& destPath) {
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return;
  if ((size_t)idx >= model_.size()) return;   // 2026-11-01：同 StartDragOut 的上界检查
  const b5::Item it = model_[(size_t)idx];
  b5::DragOutRecord rec;
  rec.itemPath = it.path;
  rec.ownedCopyPath = it.ownedCopy ? it.path : std::wstring();
  rec.destPath = destPath;
  rec.effect = b5::DropEffect::Move;
  rec.itemRemoved = true;   // §7.9.1 第 3 条：move ⇒ 条目同步移除
  rec.removed.item = it;
  rec.removed.index = idx;
  model_.erase(model_.begin() + idx);
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::DragOut;
  ur.dragOut = std::move(rec);
  ur.label = L"拖出（移动）";
  undo_->Push(std::move(ur));
  ApplyModelAndPersist(L"拖出移动（夹具）→ 条目同步移除");
}


void FolderWindow::simulateDragOutCopyForTest(int cell, const std::wstring& destPath) {
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return;
  if ((size_t)idx >= model_.size()) return;   // 2026-11-01：同 StartDragOut 的上界检查
  const b5::Item it = model_[(size_t)idx];
  b5::DragOutRecord rec;
  rec.itemPath = it.path;
  rec.ownedCopyPath = it.ownedCopy ? it.path : std::wstring();
  rec.destPath = destPath;
  rec.effect = b5::DropEffect::Copy;
  rec.itemRemoved = false;   // 复制语义：条目与副本都保留
  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::DragOut;
  ur.dragOut = std::move(rec);
  ur.label = L"拖出（复制）";
  undo_->Push(std::move(ur));
  Log::Info(L"B5 拖出完成（复制语义，夹具）：条目保留；提示= " +
            b5::DragOutToast(b5::DropEffect::Copy, destPath));
}
#endif

// ===========================================================================
// B6：面板级右键菜单（设计-v6 §3 冻结 7 项）
//   与条目菜单刻意分开：条目菜单的 id 是 1..6，面板菜单用 201+，
//   避免"同一个 id 在两个菜单里含义不同"这类静默误判。
// ===========================================================================
const std::vector<std::wstring>& FolderWindow::PanelMenuLabels() {
  // 顶层 8 项，顺序即菜单顺序（"排序方式"在真实菜单里是子菜单，这里记顶层文案）
  static const std::vector<std::wstring> kLabels = {
      L"展开/收起", L"切换为固定模式", L"新建程序文件夹", L"重命名", L"排序方式",
      L"打开数据文件夹", L"设置", L"退出",
  };
  return kLabels;
}

std::vector<std::wstring> FolderWindow::PanelMenuLabelsForState() const {
  auto labels = PanelMenuLabels();
  labels[1] = fixedMode_ ? L"切换为缩放模式" : L"切换为固定模式";
  return labels;
}

int FolderWindow::ShowPanelMenu() {
#ifdef MF_WITH_PROBES
  if (injectedPanelChoice_ != -2) {   // 夹具注入：不弹真实菜单
    if (GetCapture() == hwnd_ && hwnd_) ReleaseCapture();  // 模拟系统菜单接管捕获
    const int id = injectedPanelChoice_;
    injectedPanelChoice_ = -2;
    return id;
  }
#endif
  if (!hwnd_) return kPanelMenuNone;

  HMENU menu = CreatePopupMenu();
  if (!menu) return kPanelMenuNone;
  HMENU sort = CreatePopupMenu();
  if (sort) {
    AppendMenuW(sort, MF_STRING, kPanelMenuSortByName, L"按名称");
    AppendMenuW(sort, MF_STRING, kPanelMenuSortByAdded, L"按添加顺序");
  }

  const auto labels = PanelMenuLabelsForState();
  AppendMenuW(menu, fixedMode_ ? (MF_STRING | MF_GRAYED) : MF_STRING, kPanelMenuToggle,
              labels[0].c_str());
  AppendMenuW(menu, MF_STRING, kPanelMenuToggleFixedMode, labels[1].c_str());
  AppendMenuW(menu, MF_STRING, kPanelMenuNewFolder, labels[2].c_str());
  AppendMenuW(menu, MF_STRING, kPanelMenuRenameFolder, labels[3].c_str());
  if (sort) {
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sort, labels[4].c_str());
  } else {
    AppendMenuW(menu, MF_STRING, kPanelMenuSortByName, labels[4].c_str());
  }
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kPanelMenuOpenData, labels[5].c_str());
  AppendMenuW(menu, MF_STRING, kPanelMenuSettings, labels[6].c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kPanelMenuExit, labels[7].c_str());

  POINT pt{};
  GetCursorPos(&pt);
  const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                                       pt.x, pt.y, hwnd_, nullptr);
  // 子菜单句柄随父菜单销毁；不要单独 DestroyMenu（会二次释放）
  DestroyMenu(menu);
  Log::Info(L"B6 面板菜单：选择 id=" + std::to_wstring(cmd));
  return cmd == 0 ? kPanelMenuNone : cmd;
}

bool FolderWindow::SortModel(bool byName) {
  if (model_.empty()) return true;
  auto previous = model_;

  // 记撤销：排序也是一次重排（A14 的"逐步还原"不能因为换了个入口就断链）
  auto rec = b5::CaptureOrder(model_);

  if (byName) {
    std::stable_sort(model_.begin(), model_.end(), [](const b5::Item& a, const b5::Item& b) {
      std::wstring an = b5::DisplayNameFor(a);
      std::wstring bn = b5::DisplayNameFor(b);
      for (auto& c : an) c = (wchar_t)towlower(c);
      for (auto& c : bn) c = (wchar_t)towlower(c);
      return an < bn;
    });
  } else {
    // N-06：新条目的加入次序在创建占位时已确定，与路径、插入位置和完成顺序无关。
    std::sort(model_.begin(), model_.end(), [](const b5::Item& a, const b5::Item& b) {
      return a.itemId < b.itemId;
    });
  }

  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Reorder;
  ur.reorder = std::move(rec);
  const wchar_t* label = byName ? L"按名称排序" : L"按添加顺序排序";
  ur.label = label;
  if (!ApplyModelAndPersist(label, &previous)) return false;
  undo_->Push(std::move(ur));
  return true;
}

bool FolderWindow::InvokePanelMenuItem(int id) {
  lastPanelMenuAction_ = id;
  switch (id) {
    case kPanelMenuToggle:
      ToggleExpand();
      return true;
    case kPanelMenuSortByName:
      return SortModel(true);
    case kPanelMenuSortByAdded:
      return SortModel(false);
    case kPanelMenuToggleFixedMode:
    case kPanelMenuNewFolder:
    case kPanelMenuRenameFolder:
    case kPanelMenuOpenData:
    case kPanelMenuSettings:
    case kPanelMenuExit:
      // 需要配置/系统目录/另一个窗口 ⇒ 交给 main（这里只负责"选中了哪一项"）
      if (panelMenu_) {
        panelMenu_(id);
        return true;
      }
      Log::Warn(L"B6 面板菜单：未安装面板菜单钩子，动作 " + std::to_wstring(id) + L" 无人处理");
      return false;
    default:
      return false;
  }
}

}  // namespace mf
