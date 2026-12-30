#include "b5/DropCopyService.h"

#include <shlobj_core.h>
#include <algorithm>
#include <mutex>
#include <utility>

#include "common/Log.h"
#include "common/Util.h"

namespace mf::b5 {
// 结果持有临时文件句柄。只有 UI 找回原占位后才能发布，绝不按源路径清理。
struct StagedDrop {
  HANDLE file = INVALID_HANDLE_VALUE;
  bool published = false;
  bool deletePending = false;
  ~StagedDrop() {
    if (file == INVALID_HANDLE_VALUE) return;
    if (!published && !deletePending) {
      FILE_DISPOSITION_INFO remove{TRUE};
      if (!SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove))) {
        FILE_BASIC_INFO basic{};
        basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;  // 只读源文件的副本
        SetFileInformationByHandle(file, FileBasicInfo, &basic, sizeof(basic));
        SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
      }
    }
    CloseHandle(file);
  }

  // 不覆盖发布。别的任务可能在目录枚举后抢先取得同一个名字。
  bool Publish(std::wstring& path, const std::wstring& source) {
    if (deletePending) {
      FILE_DISPOSITION_INFO keep{FALSE};
      if (!SetFileInformationByHandle(file, FileDispositionInfo, &keep, sizeof(keep))) return false;
      deletePending = false;
    }
    const auto slash = path.find_last_of(L"\\/");
    const auto prefix = slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash + 1);
    const auto base = FileNameOf(source);
    for (int n = 1; n <= 10000; ++n) {
      if (TryRename(path)) {
        CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
        return true;
      }
      const auto error = GetLastError();
      if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) return false;
      path = prefix + std::to_wstring(n) + L"-" + base;
    }
    return false;
  }

  bool TryRename(const std::wstring& path) {
    const DWORD bytes = static_cast<DWORD>(path.size() * sizeof(wchar_t));
    std::vector<BYTE> buf(sizeof(FILE_RENAME_INFO) + bytes);
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buf.data());
    info->ReplaceIfExists = FALSE;
    info->FileNameLength = bytes;
    memcpy(info->FileName, path.data(), bytes);
    published = SetFileInformationByHandle(file, FileRenameInfo, info, (DWORD)buf.size()) != FALSE;
    return published;
  }
};

struct DropResult {
  uint64_t id;
  std::wstring path;
  std::shared_ptr<StagedDrop> staged;  // 外部引用不持有临时文件
};

struct CopySink {

  explicit CopySink(std::function<void()> wake) : notify(std::move(wake)) {}
  const std::function<void()> notify;
  std::mutex mu;
  std::atomic_bool cancelled{false};
  std::vector<DropResult> done;
#ifdef MF_WITH_PROBES
  std::function<void()> beforePost;
  std::function<void(const std::atomic_bool&)> onProgress;
#endif
};
namespace {
DWORD CALLBACK DropProgress(LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER,
                            DWORD, DWORD, HANDLE, HANDLE, LPVOID context) {
  auto* sink = static_cast<CopySink*>(context);
#ifdef MF_WITH_PROBES
  if (sink->onProgress) sink->onProgress(sink->cancelled);
#endif
  return sink->cancelled ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

DropResult StageCopy(uint64_t id, const std::wstring& src, const std::wstring& root, CopySink* sink) {
  DropResult failed{id, {}, {}};
  if (root.empty()) return failed;
  SHCreateDirectoryExW(nullptr, root.c_str(), nullptr);
  std::vector<std::wstring> taken;
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      taken.push_back(root + L"\\" + fd.cFileName);
    } while (!sink->cancelled && FindNextFileW(h, &fd));
    FindClose(h);
  }
  auto target = PlanOwnedCopyPath(root, src, taken);
  GUID guid{};
  wchar_t name[40]{};
  if (target.empty() || sink->cancelled || FAILED(CoCreateGuid(&guid)) ||
      !StringFromGUID2(guid, name, 40)) return failed;
  const auto temp = root + L"\\.mf-" + name + L".part";
  auto stage = std::make_shared<StagedDrop>();
  if (!CopyFileExW(src.c_str(), temp.c_str(), DropProgress, sink, nullptr, COPY_FILE_FAIL_IF_EXISTS))
    return failed;  // PROGRESS_CANCEL 由系统删除部分副本
  stage->file = CreateFileW(temp.c_str(), DELETE | FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (stage->file == INVALID_HANDLE_VALUE) {
    DeleteFileW(temp.c_str());
    return failed;
  }
  // 即使进程在发布前退出，系统关闭句柄时也可回收暂存文件。
  FILE_DISPOSITION_INFO remove{TRUE};
  stage->deletePending = SetFileInformationByHandle(stage->file, FileDispositionInfo,
                                                    &remove, sizeof(remove)) != FALSE;
  return {id, std::move(target), std::move(stage)};
}

void PostCopyResult(const std::shared_ptr<CopySink>& sink, DropResult result) {
#ifdef MF_WITH_PROBES
  if (sink->beforePost) sink->beforePost();
#endif
  std::lock_guard<std::mutex> lk(sink->mu);
  if (sink->cancelled) return;
  const bool wake = sink->done.empty();
  sink->done.push_back(std::move(result));
  if (wake && sink->notify) sink->notify();
}

bool ApplyResults(const std::shared_ptr<CopySink>& sink, std::vector<Item>& items,
                  const std::wstring& root, std::vector<std::wstring>* failed = nullptr) {
  if (!sink) return false;
  std::vector<DropResult> done;
  {
    std::lock_guard<std::mutex> lk(sink->mu);
    if (sink->done.empty()) return false;
    done.swap(sink->done);
  }
  bool changed = false;
  for (auto& r : done) {
    // 用稳定占位 id 找条目，**绝不用下标**：复制期间删除/排序会让下标漂移。
    int idx = -1;
    for (size_t i = 0; i < items.size(); ++i) {
      if (items[i].placeholderId == r.id) {
        idx = (int)i;
        break;
      }
    }
    if (idx < 0) {
      Log::Info(L"B5 占位已不存在，放弃发布副本");
      continue;
    }
    if (r.path.empty() || (r.staged && !r.staged->Publish(r.path, items[(size_t)idx].sourcePath))) {
      if (failed) failed->push_back(FileNameOf(items[(size_t)idx].sourcePath));
      Log::Error(L"B5 拖入失败，移除占位: " + items[(size_t)idx].sourcePath);
      items.erase(items.begin() + idx);
      changed = true;
      continue;
    }
    auto& it = items[(size_t)idx];
    // 磁盘因真实冲突产生 `1-原名` 避让时，面板显示名仍保留源文件去后缀原名，不泄露内部编号
    const std::wstring srcName = FileNameOf(it.sourcePath);
    const std::wstring dstName = FileNameOf(r.path);
    if (it.display.empty() && !srcName.empty() && _wcsicmp(srcName.c_str(), dstName.c_str()) != 0) {
      std::wstring stem = srcName;
      const size_t dot = stem.find_last_of(L'.');
      if (dot != std::wstring::npos && dot > 0) stem.resize(dot);
      it.display = std::move(stem);
    }
    it.path = r.path;
    it.ownedCopy = IsUnderRoot(r.path, root);
    it.origin = it.ownedCopy ? ItemOrigin::OwnedCopy : ItemOrigin::External;
    it.missing = false;
    it.placeholderId = 0;
    changed = true;
    Log::Info(L"B5 拖入完成: " + r.path);
  }
  return changed;
}

}  // namespace

DropCopyService::DropCopyService(std::function<void()> notify)
    : sink_(std::make_shared<CopySink>(std::move(notify))) {}

DropCopyService::~DropCopyService() {
  if (sink_) Stop(GetTickCount64());
}

bool DropCopyService::Start(const std::vector<std::wstring>& accepted,
                            const std::vector<uint64_t>& placeholderIds,
                            const std::wstring& ownedRoot) {
  if (!sink_ || accepted.empty() || accepted.size() != placeholderIds.size()) return false;
  const auto sink = sink_;
  try {
    workers_.emplace_back([accepted, placeholderIds, ownedRoot, sink]() {
      for (size_t i = 0; i < accepted.size() && i < placeholderIds.size(); ++i) {
        if (sink->cancelled) break;
        const std::wstring& src = accepted[i];
        const IngestAction act = DecideIngest(src, false, false);
        if (act != IngestAction::CopyIntoOwned) {
          // .exe：不复制实体，直接定稿（worker 只投递结果，定稿仍在 UI 线程做）
          PostCopyResult(sink, {placeholderIds[i], src, {}});
          continue;
        }
        PostCopyResult(sink, StageCopy(placeholderIds[i], src, ownedRoot, sink.get()));
      }
    });
  } catch (...) {
    return false;
  }
  return true;
}

std::shared_ptr<CopySink> DropCopyService::Stop(ULONGLONG deadline) {
  auto sink = std::move(sink_);
  if (!sink) return {};
  auto waitUntil = [](std::thread& t, ULONGLONG end) {
    const auto now = GetTickCount64();
    return WaitForSingleObject((HANDLE)t.native_handle(), end > now ? (DWORD)(end - now) : 0)
           == WAIT_OBJECT_0;
  };
  for (auto& t : workers_) {
    if (!waitUntil(t, deadline)) break;
    t.join();
  }
  {
    std::lock_guard<std::mutex> lock(sink->mu);
    sink->cancelled = true;  // 与最后一次通知互斥，之后不得再投递 HWND
  }
  for (auto& t : workers_) {
    if (!t.joinable()) continue;
    CancelSynchronousIo((HANDLE)t.native_handle());
    const auto cancelEnd = (std::max)(deadline, GetTickCount64()) + 250;
    if (waitUntil(t, cancelEnd)) t.join();
    else t.detach();  // 驱动未及时响应取消，只允许独立任务自行收尾
  }
  workers_.clear();
  return sink;
}

bool DropCopyService::Finish(ULONGLONG deadline, std::vector<Item>& items, const std::wstring& root) {
  return ApplyResults(Stop(deadline), items, root);
}

bool DropCopyService::Drain(std::vector<Item>& items, const std::wstring& root, std::vector<std::wstring>* failed) {
  // 2026-10-25（P2 收尾）：把已经结束的复制线程 join 掉并移除，避免长期运行/多次拖入
  //   累积线程句柄（线程对象 joinable 不会自动释放 OS 句柄）。
  for (auto it = workers_.begin(); it != workers_.end();) {
    if (it->joinable() &&
        WaitForSingleObject((HANDLE)it->native_handle(), 0) == WAIT_OBJECT_0) {
      it->join();
      it = workers_.erase(it);
    } else {
      ++it;
    }
  }
  return ApplyResults(sink_, items, root, failed);
}

int DropCopyService::Pending() const {
  const auto sink = sink_;
  if (!sink) return 0;
  std::lock_guard<std::mutex> lk(sink->mu);
  return (int)sink->done.size();
}

#ifdef MF_WITH_PROBES
void DropCopyService::OnProgressForTest(std::function<void(const std::atomic_bool&)> hook) {
  sink_->onProgress = std::move(hook);
}

void DropCopyService::BeforePostForTest(std::function<void()> hook) {
  sink_->beforePost = std::move(hook);
}
#endif

}  // namespace mf::b5
