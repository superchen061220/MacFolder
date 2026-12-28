#include "b5/ItemStorage.h"
#include "config/ConfigStore.h"

#include <algorithm>
#include <utility>
#include "common/Log.h"
#include "common/Util.h"

namespace mf::b5 {

bool ItemStorage::Commit(const std::vector<Item>& items, Failure failure) const {
  if (!save) return true;
  FolderConfig* target = folder ? folder() : nullptr;
  if (!target) return false;
  const bool hadItems = target->hasItems;
  std::vector<ConfigItem> oldItems;
  if (failure == Failure::Rollback) oldItems = std::move(target->items);
  ToConfig(items, target);
  if (save()) return true;
  if (failure == Failure::Rollback) {
    target->items = std::move(oldItems);
    target->hasItems = hadItems;
  }
  return false;
}

void UndoBackups::Clear() {
  for (const auto& bak : ownedBackups_) {
    if (!bak.empty()) DeleteFileW(bak.c_str());
  }
  ownedBackups_.clear();
}
// 把文件从备份还原到指定路径。
UndoBackups::RestoreResult UndoBackups::Restore(const std::wstring& backup,
                                                            const std::wstring& target) {
  if (backup.empty() || target.empty()) return RestoreResult::Retry;
  // N-01：已请求恢复的副本不能再按废弃备份清理，失败后即使退出也应保留。
  std::erase(ownedBackups_, backup);
  // 同目录改名且绝不覆盖。只有确认源和目标都不存在时才允许只恢复条目（KI-294）。
  if (!MoveFileExW(backup.c_str(), target.c_str(), 0)) {
    const DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND &&
        GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetLastError() == ERROR_FILE_NOT_FOUND) {
      return RestoreResult::Missing;
    }
    Log::Warn(L"B5 从备份恢复失败，保留备份供重试，错误码=" + std::to_wstring(error) +
              L"，备份=" + backup + L"，目标=" + target);
    return RestoreResult::Retry;
  }
  Log::Info(L"B5 已从备份恢复 owned 副本: " + target);
  return RestoreResult::Restored;
}

std::wstring UndoBackups::Backup(const std::wstring& path) {
  // 备份名：<同目录>\.<文件名>.b5bak-<pid>-<seq>（同目录 ⇒ 同一卷 ⇒ 移动是改名，不需要拷贝）
  const size_t slash = path.find_last_of(L"\\/");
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

}  // namespace mf::b5
