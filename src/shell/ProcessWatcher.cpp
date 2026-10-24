// MacFolder · shell/ProcessWatcher.cpp
// F7 的实现：判定口径（纯函数）+ 进程快照（Win32）。

#include "shell/ProcessWatcher.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <vector>

#include "shell/ShortcutService.h"

namespace mf {

namespace {

std::wstring Lower(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](wchar_t c) { return (wchar_t)::towlower(c); });
  return s;
}

// 扩展名（含点，小写）。无扩展名 ⇒ 空
std::wstring ExtensionLower(const std::wstring& path) {
  const size_t dot = path.find_last_of(L'.');
  const size_t sep = path.find_last_of(L"\\/");
  if (dot == std::wstring::npos) return L"";
  if (sep != std::wstring::npos && dot < sep) return L"";   // 点出现在目录部分
  return Lower(path.substr(dot));
}

std::wstring BasenameLower(const std::wstring& path) {
  const size_t sep = path.find_last_of(L"\\/");
  const std::wstring name = (sep == std::wstring::npos) ? path : path.substr(sep + 1);
  return Lower(name);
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
  std::vector<DWORD> pids(1024);
  DWORD needed = 0;
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (!EnumProcesses(pids.data(), (DWORD)(pids.size() * sizeof(DWORD)), &needed)) return names;
    const size_t count = needed / sizeof(DWORD);
    if (count < pids.size()) {
      pids.resize(count);
      break;
    }
    pids.resize(pids.size() * 2);   // 进程数在两次调用之间涨了 ⇒ 扩容重来
  }
  for (DWORD pid : pids) {
    if (pid == 0) continue;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) continue;   // 提权/系统进程：打不开就跳过（不假装它在跑）
    wchar_t buf[MAX_PATH * 2]{};
    DWORD size = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    if (QueryFullProcessImageNameW(h, 0, buf, &size) && size > 0) {
      names.insert(BasenameLower(std::wstring(buf, size)));
    }
    CloseHandle(h);
  }
  return names;
}

bool ProcessWatcher::IsRunning(const std::wstring& exeName,
                               const std::set<std::wstring>& snapshot) {
  if (exeName.empty()) return false;
  return snapshot.find(Lower(exeName)) != snapshot.end();
}

}  // namespace mf
