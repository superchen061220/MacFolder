#pragma once
// MacFolder · shell/ProcessWatcher.h
// F7（D19 · UI-v8 §11.2）「运行中指示点」的**判定口径**与进程快照采集。

#include <set>
#include <string>

namespace mf {

// 判定口径**只有一种**（别在别处再发明一套）：
//   · `.exe`  → 按**文件名**（basename，大小写不敏感）匹配运行中的进程；
//   · `.lnk`  → 先解析目标，再按**目标文件名**匹配（解析不出文件路径 ⇒ 不显示）；
//   · 其它一切（`.url` / 文档 / 文件夹 / PIDL-only / UWP 的 `shell:AppsFolder` 项）⇒ **不显示**。
//
// ⚠ 为什么 UWP 必须显式排除（KI-033 的定稿取舍）：UWP 的宿主是 `ApplicationFrameHost.exe`，
//   多个 UWP 共用同一宿主 —— 按名匹配**必然误报**（"某个 UWP 在运行"会被显示成
//   "这个条目在运行"）。要支持得走 `IApplicationActivationManager` 的 AUMID + 进程归属查询，
//   属另立项；本批按"不显示"处理，并在对照表里写明这是**刻意取舍**。
class ProcessWatcher {
 public:
  // 路径 → 被跟踪的 exe 文件名（**小写**）。不跟踪 ⇒ 空串。
  //   ⚠ 对 `.lnk` 会走一次 shell 解析（几十 µs），**只在 SetItems 时调用**，不要放进帧循环。
  static std::wstring TrackableExeName(const std::wstring& path);

  // 运行中进程的文件名快照（小写 basename 集合）。
  //   实现：`EnumProcesses` + `QueryFullProcessImageNameW`；打不开的进程（提权进程）跳过。
  static std::set<std::wstring> Snapshot();

  // 大小写不敏感匹配。空名**恒 false** —— "不跟踪"不能因为快照里恰好有空项而变 true。
  static bool IsRunning(const std::wstring& exeName, const std::set<std::wstring>& snapshot);
};

}  // namespace mf
