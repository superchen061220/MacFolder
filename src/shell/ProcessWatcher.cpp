// MacFolder · shell/ProcessWatcher.cpp
// F7 的实现：判定口径（纯函数）+ 进程快照（Win32）。

#include "shell/ProcessWatcher.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <utility>

#include "shell/ShortcutService.h"
#include "common/Util.h"

namespace mf {

namespace {

// 扩展名（含点，小写）。无扩展名 ⇒ 空
std::wstring ExtensionLower(const std::wstring& path) {
  const size_t dot = path.find_last_of(L'.');
  const size_t sep = path.find_last_of(L"\\/");
  if (dot == std::wstring::npos) return L"";
  if (sep != std::wstring::npos && dot < sep) return L"";   // 点出现在目录部分
  return ToLower(path.substr(dot));
}

std::wstring BasenameLower(const std::wstring& path) {
  const size_t sep = path.find_last_of(L"\\/");
  const std::wstring name = (sep == std::wstring::npos) ? path : path.substr(sep + 1);
  return ToLower(name);
}

// 去掉两端引号与首尾空白（拖进来的路径经常带引号）
std::wstring TrimPath(std::wstring p) {
  while (!p.empty() && (p.front() == L' ' || p.front() == L'\t')) p.erase(p.begin());
  while (!p.empty() && (p.back() == L' ' || p.back() == L'\t')) p.pop_back();
  if (p.size() >= 2 && p.front() == L'"' && p.back() == L'"') p = p.substr(1, p.size() - 2);
  return p;
}

}  // namespace

std::wstring ProcessWatcher::TrackableExeName(const std::wstring& rawPath) {
  const std::wstring path = TrimPath(rawPath);
  if (path.empty()) return L"";
  const std::wstring ext = ExtensionLower(path);

  if (ext == L".exe") return BasenameLower(path);

  if (ext == L".lnk") {
    // .lnk 只有"目标本身是 exe"才跟踪：文档 / URL / AppsFolder(PIDL-only) 一律不显示。
    //   PIDL-only 的 lnk（控制面板项、UWP）`GetPath` 返回空 ⇒ 这里自然落到"不跟踪"，
    //   正是 KI-033 要的语义。
    ShortcutService sc;
    const ShortcutInfo info = sc.Parse(path);
    if (!info.ok) return L"";
    if (info.target.empty()) return L"";
    if (ExtensionLower(info.target) != L".exe") return L"";
    return BasenameLower(info.target);
  }

  return L"";   // .url / 文档 / 文件夹 / 其它 → 不显示
}

std::set<std::wstring> ProcessWatcher::Snapshot() {
  std::set<std::wstring> names;
  // F7 只匹配文件名，直接读快照自带的文件名，避免对每个 PID 再查一次完整路径。
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return names;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (Process32FirstW(snapshot, &entry)) {
    do {
      if (!entry.th32ProcessID || !entry.szExeFile[0]) continue;
      auto name = BasenameLower(entry.szExeFile);
      if (names.contains(name)) continue;
      // 继续跳过不可访问的进程，同名进程只需有一个可以访问。
      HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
      if (!h) continue;
      CloseHandle(h);
      names.insert(std::move(name));
    } while (Process32NextW(snapshot, &entry));
    }
  CloseHandle(snapshot);
  return names;
}

bool ProcessWatcher::IsRunning(const std::wstring& exeName,
                               const std::set<std::wstring>& snapshot) {
  if (exeName.empty()) return false;
  return snapshot.find(ToLower(exeName)) != snapshot.end();
}

}  // namespace mf
