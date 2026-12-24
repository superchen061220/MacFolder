#pragma once

#include <functional>
#include "b5/ItemModel.h"

namespace mf::b5 {

// 每次保存时重新取配置，避免 folders 扩容后指针失效。
struct ItemStorage {
  enum class Failure { Rollback, RetryLater };
  std::function<FolderConfig*()> folder;
  std::function<bool()> save;
  bool Commit(const std::vector<Item>& items, Failure failure) const;
};

// 只管理本窗口建立的撤销备份。请求过恢复的文件即使恢复失败也不得清理。
class UndoBackups {
 public:
  enum class RestoreResult { Restored, Missing, Retry };
  std::wstring Backup(const std::wstring& path);
  RestoreResult Restore(const std::wstring& backup, const std::wstring& target);
  void Clear();

 private:
  std::vector<std::wstring> ownedBackups_;
  uint64_t backupSeq_ = 0;
};

}  // namespace mf::b5
