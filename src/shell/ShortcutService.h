#pragma once
// MacFolder · shell/ShortcutService.h
// B2′：.lnk 解析（IShellLinkW + IPersistFile）+ RemoveReference（设计-v4 §7.3）。

#include <windows.h>
#include <shobjidl_core.h>

#include <string>

namespace mf {

struct ShortcutInfo {
  bool ok = false;
  std::wstring path;        // .lnk 路径
  std::wstring target;      // 解析出的目标
  std::wstring args;
  std::wstring workDir;
  std::wstring desc;
  std::wstring iconPath;    // 图标位置（iconPath,iconIndex）
  int iconIndex = 0;
  HRESULT hr = S_OK;
  double ms = 0.0;
};

class ShortcutService {
 public:
  ShortcutInfo Parse(const std::wstring& lnkPath);
  // RemoveReference（设计-v4 §7.3）：失效清理第一步——返回目标是否还存在。
  // 真正的"删除失效条目"动作归 B5/F3（本批只提供判定）。
  static bool TargetExists(const ShortcutInfo& info);
};

}  // namespace mf
