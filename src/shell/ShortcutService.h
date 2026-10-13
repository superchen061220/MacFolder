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

// 目标状态判定（KI-067 修复后的**唯一失效口径**）。
// 为什么需要三态而不是 bool：`GetPath` 返回空**不等于**链接失效 ——
// 控制面板项 / `shell:AppsFolder` / URL 快捷方式这类 **PIDL-only** 目标本来就没有文件路径，
// 链接完全有效。若把它判成失效，B5/F3「失效清理」会提示用户"移除引用"一个**有效条目**。
enum class TargetVerdict {
  HasTarget,        // 有路径且路径存在 → 正常
  TargetMissing,    // 有路径但路径不存在 → **这才是"失效"**（A7 灰显 / F3 清理的判据）
  NoPathUnknown,    // 无路径（PIDL-only 等）→ **不得判失效**，交由 shellResolvable 辅助记录
};

struct TargetCheck {
  bool hasPath = false;
  bool exists = false;          // 仅 hasPath 为真时有意义
  bool shellResolvable = false; // .lnk 自身能否被 shell 解析（无路径情形下的辅助证据）
  TargetVerdict verdict = TargetVerdict::NoPathUnknown;
  std::wstring reason;          // 可读原因，进证据
};

class ShortcutService {
 public:
  ShortcutInfo Parse(const std::wstring& lnkPath);
  // 失效判定入口（设计-v4 §7.3 的"目标失效检测"）。**调用方一律用 check.verdict**，
  // 不要用 `info.target.empty()` 或 `!FileExists(target)` 自行拼判据（那正是 KI-067 的成因）。
  static TargetCheck CheckTarget(const ShortcutInfo& info);
};

}  // namespace mf
