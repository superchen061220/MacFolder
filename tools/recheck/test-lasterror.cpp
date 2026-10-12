#include <windows.h>

#include <shlobj_core.h>

#include <cstdio>
#include <string>

#include "app/SingleInstance.h"
#include "common/Log.h"

using namespace mf;

// 复检夹具：验证 SingleInstance::Acquire() 的 Role 判定是否会被**上一次 API 遗留的
// ERROR_ALREADY_EXISTS** 污染。
// 机制假设：Acquire() 用 GetLastError()==ERROR_ALREADY_EXISTS 判 Secondary，
//   但 CreateMutexW **成功新建**时不保证清零 last-error；而 main.cpp 里在 Acquire 之前
//   调用了 Log::Init → SHCreateDirectoryExW(已存在的目录) → 明确返回 ERROR_ALREADY_EXISTS(183)。
int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);

  Log::Info(L"===== 复检夹具 test-lasterror 开始 =====");

  wchar_t dir[MAX_PATH]{};
  SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, dir);
  std::wstring appdir = std::wstring(dir) + L"\\MacFolder";

  // A：干净起点 —— 先明确把 last-error 归零，再 Acquire（应当 Primary）
  SetLastError(0);
  {
    SingleInstance::Role r = SingleInstance::Acquire();
    Log::Info(std::wstring(L"A 先 SetLastError(0) 再 Acquire → Role=") +
              (r == SingleInstance::Role::Primary ? L"Primary" : L"Secondary"));
  }

  // B：模拟 main.cpp 的真实顺序 —— SHCreateDirectoryExW(已存在目录) 之后立刻 Acquire
  //    （本夹具已持有 mutex，所以这里看的是"同一个进程内 last-error 是否被污染"这一机制本身）
  HRESULT hr = SHCreateDirectoryExW(nullptr, appdir.c_str(), nullptr);
  DWORD afterMkdir = GetLastError();
  wchar_t buf[320]{};
  _snwprintf_s(buf, _TRUNCATE,
               L"B SHCreateDirectoryExW('%s') → hr=0x%08X  GetLastError=%lu  (ERROR_ALREADY_EXISTS=%lu)",
               appdir.c_str(), (unsigned)hr, afterMkdir, (unsigned long)ERROR_ALREADY_EXISTS);
  Log::Info(buf);

  // C：CreateMutexW 新建（无重名）之后，GetLastError 是否仍是被污染的值？
  //    用一个绝不会重名的名字，保证是"新建"路径。
  std::wstring unique = L"Global\\MacFolder.Recheck." + std::to_wstring(GetCurrentProcessId());
  SetLastError(ERROR_ALREADY_EXISTS);          // 故意种下污染值（= SHCreateDirectoryExW 的遗留）
  HANDLE h = CreateMutexW(nullptr, TRUE, unique.c_str());
  DWORD afterCreate = GetLastError();
  _snwprintf_s(buf, _TRUNCATE,
               L"C 种下 last-error=183 后 CreateMutexW(全新名字) → handle=%p  GetLastError=%lu  "
               L"→ 判定结果会是 %s",
               (void*)h, afterCreate,
               (afterCreate == ERROR_ALREADY_EXISTS) ? L"Secondary（错误！其实是新建）" : L"Primary");
  Log::Info(buf);
  if (h) CloseHandle(h);

  // D：对照 —— 同一个全新名字，若先把 last-error 清零，再看
  std::wstring unique2 = L"Global\\MacFolder.Recheck2." + std::to_wstring(GetCurrentProcessId());
  SetLastError(0);
  HANDLE h2 = CreateMutexW(nullptr, TRUE, unique2.c_str());
  DWORD afterCreate2 = GetLastError();
  _snwprintf_s(buf, _TRUNCATE,
               L"D 清零 last-error 后 CreateMutexW(全新名字) → handle=%p  GetLastError=%lu",
               (void*)h2, afterCreate2);
  Log::Info(buf);
  if (h2) CloseHandle(h2);

  Log::Info(L"===== 复检夹具 test-lasterror 结束 =====");
  Log::Shutdown();
  return 0;
}
