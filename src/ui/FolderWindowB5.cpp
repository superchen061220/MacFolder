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

// 2026-10-25（P1 修复）：桥改成 FolderWindow 成员（dropBridge_），不再有进程级单例。
//   旧实现 g_bridgeForWindow 在第二个文件夹注册时被覆盖，销毁任意窗口又会 delete
//   最后一个窗口的桥 —— 多文件夹下是 UAF + 泄漏。见 known-issues/本轮审查。

// 后台复制的完成通知队列：每个窗口一个 sink（shared_ptr），worker 只持有 sink，
// **不持有 FolderWindow***。窗口销毁时先置 alive=false 再 join，避免回调摸到已析构对象。
using CopySink = PendingCopySink;

void PostCopyResult(const std::shared_ptr<CopySink>& sink, uint64_t placeholderId,
                    const std::wstring& finalPath) {
  if (!sink) return;
  std::lock_guard<std::mutex> lk(sink->mu);
  if (!sink->alive) return;
  sink->done.emplace_back(placeholderId, finalPath);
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
  // B6：「排序方式 → 按添加顺序」要有"添加顺序"可回退。这里记一份**路径快照**，
  //   不依赖 item 的其它字段（重命名不该打乱它）。
  addedOrder_.clear();
  addedOrder_.reserve(model_.size());
  for (const auto& m : model_) addedOrder_.push_back(m.path);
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
  // 2026-10-28（P1-3）：插入位现在是**可见**的（Renderer 会画一根指示条），
  //   而分层窗没有局部失效机制 —— 不重画就永远送不上屏（与 `hoverIndex_` 同一条纪律）。
  //   动画期不动：那一帧的 `layout` 是终态几何，画出来会与当前容器错位。
  if (hwnd_ && expanded_ && !anim_.running()) RelayoutAndRedraw();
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
  std::vector<uint64_t> placeholderIds;
  for (const auto& p : accepted) {
    b5::Item ph;
    ph.path = p;           // 占位期间先指向源，图标能立刻出来
    ph.sourcePath = p;
    ph.missing = true;     // 占位：复制完成前不解锁"移除引用"的删文件逻辑
    ph.placeholderId = nextPlaceholderId_++;
    const uint64_t id = ph.placeholderId;
    int dest = at;
    if (dest > (int)model_.size()) dest = (int)model_.size();
    model_.insert(model_.begin() + dest, std::move(ph));
    placeholderIds.push_back(id);
    ++at;
  }
  ApplyModelAndPersist(L"拖入占位条目");

  // 后台复制：worker 只做文件 IO + 往**本窗口的** sink 里放结果，不碰任何窗口状态。
  //   线程捕获的是 shared_ptr sink（不是 this）；Destroy 会 alive=false + join。
  const std::wstring ownedRoot = ownedRoot_;
  const auto sink = copySink_;
  try {
    copyThreads_.emplace_back([accepted, placeholderIds, ownedRoot, sink]() {
      for (size_t i = 0; i < accepted.size() && i < placeholderIds.size(); ++i) {
        const std::wstring& src = accepted[i];
        const b5::IngestAction act = b5::DecideIngest(src, false, false);
        if (act != b5::IngestAction::CopyIntoOwned) {
          // .exe：不复制实体，直接定稿（worker 只投递结果，定稿仍在 UI 线程做）
          PostCopyResult(sink, placeholderIds[i], src);
          continue;
        }
        PostCopyResult(sink, placeholderIds[i], FolderWindow::CopyIntoOwnedBlocking(src, ownedRoot));
      }
    });
  } catch (...) {
    // 线程建不起来：占位已经入表，保留并让用户在下次启动时看到（比静默丢条目好）
    Log::Error(L"B5 拖入：后台复制线程创建失败，占位条目保留");
    return false;
  }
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
  // 2026-10-25（P2 收尾）：把已经结束的复制线程 join 掉并移除，避免长期运行/多次拖入
  //   累积线程句柄（线程对象 joinable 不会自动释放 OS 句柄）。
  for (auto it = copyThreads_.begin(); it != copyThreads_.end();) {
    if (it->joinable() &&
        WaitForSingleObject((HANDLE)it->native_handle(), 0) == WAIT_OBJECT_0) {
      it->join();
      it = copyThreads_.erase(it);
    } else {
      ++it;
    }
  }
  std::vector<std::pair<uint64_t, std::wstring>> done;
  {
    const auto sink = copySink_;
    if (!sink) return;
    std::lock_guard<std::mutex> lk(sink->mu);
    if (sink->done.empty()) return;
    done.swap(sink->done);
  }
  bool changed = false;
  for (const auto& r : done) {
    // 用稳定占位 id 找条目，**绝不用下标**：复制期间删除/排序会让下标漂移。
    int idx = -1;
    for (size_t i = 0; i < model_.size(); ++i) {
      if (model_[i].placeholderId == r.first) {
        idx = (int)i;
        break;
      }
    }
    if (idx < 0) {
      // 用户已在复制完成前删掉占位：结果没有归属，记日志并丢弃（文件仍在 owned 目录，可手动清理）
      Log::Info(L"B5 拖入完成但占位已不存在，丢弃结果: " + r.second);
      continue;
    }
    if (r.second.empty()) {
      Log::Error(L"B5 拖入失败，移除占位: " + model_[(size_t)idx].sourcePath);
      model_.erase(model_.begin() + idx);
      changed = true;
      continue;
    }
    auto& it = model_[(size_t)idx];
    it.path = r.second;
    it.ownedCopy = b5::IsUnderRoot(r.second, ownedRoot_);
    it.origin = it.ownedCopy ? b5::ItemOrigin::OwnedCopy : b5::ItemOrigin::External;
    it.missing = false;
    it.placeholderId = 0;
    changed = true;
    Log::Info(L"B5 拖入完成: " + r.second);
  }
  if (changed) ApplyModelAndPersist(L"拖入完成");
}

int FolderWindow::pendingDropCopies() const {
  const auto sink = copySink_;
  if (!sink) return 0;
  std::lock_guard<std::mutex> lk(sink->mu);
  return (int)sink->done.size();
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
  // §7.3：移除引用**连带删除 owned 副本**（否则 owned 目录会积累孤儿文件）。
  //   只删**我们自己的**副本；指向系统/用户文件的条目（.exe、非 owned 路径）只删引用。
  //
  // ⚠⚠ 实测修正（--test-undo 第一版抓到）：这里原先用 DeleteFileW 直接删，
  //   于是撤销时**没有任何东西可以恢复** —— 产品只能提示"副本已不在，请重新拖入"，
  //   而 §7.3 明文要求"撤销时**同时恢复引用与副本**"。
  //   现在改为**移入回收站**（SHFileOperation + FOF_ALLOWUNDO）：用户从回收站可还原，
  //   撤销也能按原路径取回 —— 这才是"可撤销"的实际含义。
  if (model_[(size_t)idx].ownedCopy && b5::IsUnderRoot(model_[(size_t)idx].path, ownedRoot_)) {
    rec.ownedCopyPath = model_[(size_t)idx].path;
    // 先建同目录隐藏备份（同卷改名，原子且不碰用户回收站），再删原文件 —— 撤销时从备份取回
    rec.ownedBackupPath = BackupOwnedCopy(rec.ownedCopyPath);
    rec.ownedDeleted = !rec.ownedBackupPath.empty();
    if (!rec.ownedDeleted) {
      Log::Warn(std::wstring(L"B5 移除引用：未能为 owned 副本建立备份，本次只删引用: ") +
                LastErrorText() + L"  " + rec.ownedCopyPath);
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

// 把文件从备份还原到指定路径。
bool FolderWindow::RestoreFromBackup(const std::wstring& backup, const std::wstring& target) {
  if (backup.empty() || target.empty()) return false;
  if (GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES) {
    Log::Warn(L"B5 撤销：备份文件已不存在: " + backup);
    return false;
  }
  // 2026-10-25（P2）：目标已存在时**不要**覆盖。用户可能在移除后重新拖入同名文件；
  //   用 REPLACE_EXISTING 会把新文件静默删掉（数据丢失）。宁可不恢复并报错。
  if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
    Log::Error(L"B5 撤销：目标路径已被占用，拒绝覆盖: " + target);
    return false;
  }
  if (!MoveFileExW(backup.c_str(), target.c_str(), 0)) {
    Log::Warn(std::wstring(L"B5 从备份恢复失败: ") + LastErrorText());
    return false;
  }
  ownedBackups_.erase(std::remove(ownedBackups_.begin(), ownedBackups_.end(), backup),
                      ownedBackups_.end());
  Log::Info(L"B5 已从备份恢复 owned 副本: " + target);
  return true;
}

std::wstring FolderWindow::BackupOwnedCopy(const std::wstring& path) {
  // 备份名：<同目录>\.<文件名>.b5bak-<pid>-<seq>（同目录 ⇒ 同一卷 ⇒ 移动是改名，不需要拷贝）
  const size_t slash = path.find_last_of(L'\\');
  const std::wstring dir = (slash == std::wstring::npos) ? std::wstring() : path.substr(0, slash + 1);
  const std::wstring leaf = (slash == std::wstring::npos) ? path : path.substr(slash + 1);
  const std::wstring bak = dir + L"." + leaf + L".b5bak-" + std::to_wstring(GetCurrentProcessId()) +
                           L"-" + std::to_wstring(backupSeq_++);
  if (!MoveFileExW(path.c_str(), bak.c_str(), 0)) {   // 0 = 不覆盖既有备份
    Log::Warn(std::wstring(L"B5 建立 owned 备份失败: ") + LastErrorText());
    return std::wstring();
  }
  ownedBackups_.push_back(bak);
  Log::Info(L"B5 owned 副本已备份（撤销可恢复）: " + bak);
  return bak;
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
      // 2026-10-28（P1-4）：未知 kind（枚举扩展/内存被踩）**绝不能**落到下面的
      //   `model_ = std::move(plan.itemsAfter)` —— 那会把 itemsAfter 换成一个默认构造的
      //   空表 ⇒ 一次 Ctrl+Z 清空用户整个文件夹并**落盘**。这里跳过该条记录。
      Log::Error(L"B5 撤销：未知的撤销记录类型 " +
                 std::to_wstring((int)rec.kind) + L"，已丢弃该记录（面板未改动）");
      undo_.CommitPop();
      return false;
  }

  // 先做文件动作（失败就不弹栈，用户还能再试 —— 见 UndoStack::Peek 的注释）
  bool fileOk = true;
  bool copyRestoreFailed = false;   // P2-C：备份恢复失败 ⇒ 降级为"只还原条目"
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
  if (fileOk && plan.restoreOwnedCopy && !plan.restoreCopyFrom.empty()) {
    // §7.3：撤销"移除引用"要**同时**把 owned 副本恢复回来（从删除前建的备份）
    // ---- X-04（2026-12-21）：原路径被**别的文件**占用时不得降级还原成"健康旧条目" ----
    //   场景：移除 owned 条目后，用户又拖入同名文件；PlanOwnedCopyPath 看到原路径已空，
    //   合法地把新文件放到 owned\doc.txt。此时撤销「移除引用」：
    //   RestoreFromBackup 会按 KI-223 的防覆盖规则拒绝覆盖（正确），但 P2-C 的降级分支
    //   仍把旧条目放回模型（path 仍是 owned\doc.txt）—— RefreshMissing 只看"路径存在" ⇒
    //   missing=false ⇒ 旧条目以健康外观回归，点开却是新文件的内容（实测 NEW-CONTENT），
    //   旧内容只剩隐藏备份。这里在调用前先判目标是否被占用：占用属于"文件动作失败、
    //   可重试"，不应用 itemsAfter、不弹撤销栈，备份与记录都保留。
    if (!plan.restoreCopyTo.empty() &&
        GetFileAttributesW(plan.restoreCopyTo.c_str()) != INVALID_FILE_ATTRIBUTES) {
      const std::wstring msg =
          L"撤销未完成：原路径已被占用，旧副本仍保存在备份中；请移走占用文件后重试";
      Log::Error(L"B5 撤销：" + msg + L"（目标 " + plan.restoreCopyTo + L"，备份 " +
                 plan.restoreCopyFrom + L"）");
      lastUndoMessage_ = msg;
      return false;
    }
    fileOk = RestoreFromBackup(plan.restoreCopyFrom, plan.restoreCopyTo);
    if (!fileOk) {
      // 2026-11-30（P2-C）：备份恢复失败**不等于**整条撤销失败。旧写法有两个毛病：
      //   ① 日志写着"条目仍会还原"，实际却在这里 return 掉、条目也没回来 —— 最坏情况
      //      是「条目消失 + 文件没回来」，与日志承诺正好相反；
      //   ② 与 PlanRemoveUndo 的 NeedFile 分支（"条目回来、文件需重新拖入"）语义冲突。
      //   现在降级为 NeedFile 语义：条目照常还原，只是文件要用户重新拖入。
      //   ⚠ 只在目标路径空闲时降级（典型：备份被外部删除）；目标被别的文件占用已在上方提前
      //     返回，绝不把旧条目指向占用者的文件（X-04）。
      copyRestoreFailed = true;
      Log::Warn(L"B5 撤销：owned 副本恢复失败 —— 降级为只还原条目引用（文件需重新拖入）");
    }
  }
  if (!fileOk && !copyRestoreFailed) {
    Log::Error(L"B5 撤销：文件动作失败，本轮不弹栈（可重试）");
    return false;
  }

  // 再应用条目表
  model_ = std::move(plan.itemsAfter);
  // 2026-10-28（P0-1）：撤销把条目**加回来**之后必须重新探一次"文件还在不在"。
  //   为什么：撤销「拖出（移动）」时 `DoDragDrop` 不回报落点 ⇒ `destPath` 恒空
  //   ⇒ 走 `DestGone` 分支只还原引用，而文件其实已被用户搬走。不复探的话条目以
  //   `missing=false` 的"健康"外观回来，点它启动失败、且只在日志里留一行。
  //   `RefreshMissing` 内部对网络路径不做同步探测，代价可控（≤9×GetFileAttributes）。
  b5::RefreshMissing(&model_);
  undo_.CommitPop();
  ApplyModelAndPersist(std::wstring(L"撤销") + b5::UndoKindName(rec.kind));
  // P2-C：提示文案必须与真实结果一致（旧写法在这里仍然报"恢复条目与 owned 副本"）
  const std::wstring undoMsg =
      copyRestoreFailed ? L"已撤销：条目已恢复，但 owned 副本恢复失败，请重新拖入该文件"
                        : plan.message;
  Log::Info(L"B5 撤销完成: " + undoMsg);
  lastUndoMessage_ = undoMsg;
  return true;
}

// ===========================================================================
// 拖出（S4 · A11 的另一半）
// ===========================================================================
bool FolderWindow::StartDragOut(int cell) {
  const int idx = CellToItemIndex(cell);
  if (idx < 0) return false;
  // ⚠ 2026-11-01：CellToItemIndex 按 `max(model_.size(), items_.size())` 放宽（为了 B4 的
  //   SetItems 路径），所以这里**必须**再查 model_ 上界 —— 否则只走 SetItems 的窗口
  //   （全部 widget 探针）按到条目就会越界读 model_。同一文件 InvokeMenuItem 早就这么做了。
  if ((size_t)idx >= model_.size()) {
    Log::Warn(L"B5 拖出：该窗口没有 B5 条目模型（下标 " + std::to_wstring(idx) + L"）");
    return false;
  }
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
  //   2026-11-01：容量用 `layout_.perPage`（cols×rows），**不是** `itemsOnPage`
  //   （后者是"本页实际条目数"，最后一页会变小 ⇒ 第 2 页排序会算到错误位置）。
  const int perPage = (int)layout_.perPage;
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

// ---- 夹具：模拟拖出后的两种结果（copy / move），走产品同一条链 ----
//   与 StartDragOut 的后半段是**同一段逻辑**（条目处置 + 记撤销 + 落盘），
//   区别只在 effect 的来源：产品来自 DoDragDrop 的返回值，这里由夹具直接给。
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
  undo_.Push(std::move(ur));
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
  undo_.Push(std::move(ur));
  Log::Info(L"B5 拖出完成（复制语义，夹具）：条目保留；提示= " +
            b5::DragOutToast(b5::DropEffect::Copy, destPath));
}

// ===========================================================================
// B6：面板级右键菜单（设计-v6 §3 冻结 7 项）
//   与条目菜单刻意分开：条目菜单的 id 是 1..6，面板菜单用 201+，
//   避免"同一个 id 在两个菜单里含义不同"这类静默误判。
// ===========================================================================
const std::vector<std::wstring>& FolderWindow::PanelMenuLabels() {
  // 项与项序 = 设计-v6 §3 冻结清单（"排序方式"在真实菜单里是子菜单，这里记顶层文案）
  static const std::vector<std::wstring> kLabels = {
      L"展开/收起", L"新建程序文件夹", L"重命名", L"排序方式", L"打开数据文件夹", L"设置", L"退出",
  };
  return kLabels;
}

int FolderWindow::ShowPanelMenu() {
  if (injectedPanelChoice_ != -2) {   // 夹具注入：不弹真实菜单
    const int id = injectedPanelChoice_;
    injectedPanelChoice_ = -2;
    return id;
  }
  if (!hwnd_) return kPanelMenuNone;

  HMENU menu = CreatePopupMenu();
  if (!menu) return kPanelMenuNone;
  HMENU sort = CreatePopupMenu();
  if (sort) {
    AppendMenuW(sort, MF_STRING, kPanelMenuSortByName, L"按名称");
    AppendMenuW(sort, MF_STRING, kPanelMenuSortByAdded, L"按添加顺序");
  }

  const auto& labels = PanelMenuLabels();
  AppendMenuW(menu, MF_STRING, kPanelMenuToggle, labels[0].c_str());
  AppendMenuW(menu, MF_STRING, kPanelMenuNewFolder, labels[1].c_str());
  AppendMenuW(menu, MF_STRING, kPanelMenuRenameFolder, labels[2].c_str());
  if (sort) {
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sort, labels[3].c_str());
  } else {
    AppendMenuW(menu, MF_STRING, kPanelMenuSortByName, labels[3].c_str());
  }
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kPanelMenuOpenData, labels[4].c_str());
  AppendMenuW(menu, MF_STRING, kPanelMenuSettings, labels[5].c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kPanelMenuExit, labels[6].c_str());

  POINT pt{};
  GetCursorPos(&pt);
  const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                                       pt.x, pt.y, hwnd_, nullptr);
  // 子菜单句柄随父菜单销毁；不要单独 DestroyMenu（会二次释放）
  DestroyMenu(menu);
  Log::Info(L"B6 面板菜单：选择 id=" + std::to_wstring(cmd));
  return cmd == 0 ? kPanelMenuNone : cmd;
}

void FolderWindow::SortModel(bool byName) {
  if (model_.empty()) return;

  // 记撤销：排序也是一次重排（A14 的"逐步还原"不能因为换了个入口就断链）
  b5::ReorderRecord rec;
  for (size_t i = 0; i < model_.size(); ++i) {
    b5::ItemSnapshot s;
    s.item = model_[i];
    s.index = (int)i;
    rec.before.push_back(s);
  }

  if (byName) {
    std::stable_sort(model_.begin(), model_.end(), [](const b5::Item& a, const b5::Item& b) {
      std::wstring an = b5::DisplayNameFor(a);
      std::wstring bn = b5::DisplayNameFor(b);
      for (auto& c : an) c = (wchar_t)towlower(c);
      for (auto& c : bn) c = (wchar_t)towlower(c);
      return an < bn;
    });
  } else {
    // 按添加顺序 = 进入窗口时的路径快照；后加入的条目（不在快照里）稳定排在末尾
    auto rank = [this](const std::wstring& path) {
      for (size_t i = 0; i < addedOrder_.size(); ++i) {
        if (addedOrder_[i] == path) return (int)i;
      }
      return (int)addedOrder_.size() + 1000;
    };
    std::stable_sort(model_.begin(), model_.end(), [&rank](const b5::Item& a, const b5::Item& b) {
      return rank(a.path) < rank(b.path);
    });
  }

  b5::UndoRecord ur;
  ur.kind = b5::UndoKind::Reorder;
  ur.reorder = std::move(rec);
  ur.label = byName ? L"按名称排序" : L"按添加顺序排序";
  undo_.Push(std::move(ur));

  ApplyModelAndPersist(ur.label);
}

bool FolderWindow::InvokePanelMenuItem(int id) {
  lastPanelMenuAction_ = id;
  switch (id) {
    case kPanelMenuToggle:
      ToggleExpand();
      return true;
    case kPanelMenuSortByName:
      SortModel(true);
      return true;
    case kPanelMenuSortByAdded:
      SortModel(false);
      return true;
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
