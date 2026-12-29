// MacFolder · app/CrashHandler.cpp
// 见头文件顶部的口径说明。这里只做三件事：定位目录、写 dump、下次启动清理。

#include "app/CrashHandler.h"
#include "common/Log.h"

#include <windows.h>
#include <dbghelp.h>

#include <cstdio>

namespace mf {
namespace {

// 崩溃处理器内的重入保护：写 dump 本身再崩一次时，不要递归。
volatile LONG g_inFilter = 0;

bool DirOfLocalAppData(wchar_t* out, int cap) {
  // 不用 SHGetKnownFolderPath：它要 COM + 堆分配，这里只想要一个栈缓冲。
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", out, (DWORD)cap);
  if (n == 0 || n >= (DWORD)cap) {
    n = GetTempPathW((DWORD)cap, out);   // 兜底：%TEMP%
    if (n == 0 || n >= (DWORD)cap) return false;
    if (out[n - 1] == L'\\') out[n - 1] = L'\0';
  }
  return true;
}

}  // namespace

bool CrashDumpDir(wchar_t* out, int cap) {
  if (!out || cap <= 0) return false;
  // 夹具用：`--test-crashdump` 把子进程指到临时目录，避免往用户 %LOCALAPPDATA% 里写测试 dump。
  //   只在"显式设了环境变量"时生效，产品默认路径不变。
  DWORD n = GetEnvironmentVariableW(L"MF_CRASH_DUMP_DIR", out, (DWORD)cap);
  if (n > 0 && n < (DWORD)cap) return true;
  wchar_t base[MAX_PATH]{};
  if (!DirOfLocalAppData(base, MAX_PATH)) return false;
  _snwprintf_s(out, (size_t)cap, _TRUNCATE, L"%s\\MacFolder\\crash", base);
  return true;
}

namespace {

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
  if (InterlockedExchange(&g_inFilter, 1) != 0) return EXCEPTION_EXECUTE_HANDLER;

  wchar_t dir[MAX_PATH]{};
  if (!CrashDumpDir(dir, MAX_PATH)) return EXCEPTION_EXECUTE_HANDLER;

  // 两级目录都要建（%LOCALAPPDATA%\MacFolder 可能不存在）
  wchar_t parent[MAX_PATH]{};
  _snwprintf_s(parent, MAX_PATH, _TRUNCATE, L"%s", dir);
  wchar_t* slash = wcsrchr(parent, L'\\');
  if (slash) {
    *slash = L'\0';
    CreateDirectoryW(parent, nullptr);
  }
  CreateDirectoryW(dir, nullptr);

  SYSTEMTIME st{};
  GetLocalTime(&st);
  wchar_t path[MAX_PATH]{};
  _snwprintf_s(path, MAX_PATH, _TRUNCATE,
               L"%s\\MacFolder-%04d%02d%02d-%02d%02d%02d-p%lu.dmp", dir, st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond, (unsigned long)GetCurrentProcessId());

  HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  if (f != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION mei{};
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = ep;
    mei.ClientPointers = FALSE;
    // Normal + ThreadInfo：够还原调用栈与各线程状态，又不把整个进程地址空间搬进去。
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithThreadInfo), &mei, nullptr,
                      nullptr);
    CloseHandle(f);
  }
  // 优先完成转储，再尝试刷出尾部日志，不等待日志互斥锁。
  mf::Log::TryFlushOnCrash();

  // 交给系统继续（EXECUTE_HANDLER = 终止进程，不再弹 WER 的"正在检查解决方案"）
  return EXCEPTION_EXECUTE_HANDLER;
}

bool IsAsciiDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

// 仅匹配本程序生成的转储名：MacFolder-YYYYMMDD-HHMMSS-p<PID>.dmp（大小写不敏感）。
bool IsOwnCrashDumpName(const wchar_t* name) {
  if (!name) return false;
  constexpr const wchar_t kPrefix[] = L"MacFolder-";
  constexpr size_t kPrefixLen = 10;
  if (_wcsnicmp(name, kPrefix, kPrefixLen) != 0) return false;
  const wchar_t* p = name + kPrefixLen;
  for (int i = 0; i < 8; ++i) {
    if (!IsAsciiDigit(*p++)) return false;
  }
  if (*p++ != L'-') return false;
  for (int i = 0; i < 6; ++i) {
    if (!IsAsciiDigit(*p++)) return false;
  }
  if (*p++ != L'-') return false;
  if (*p != L'p' && *p != L'P') return false;
  ++p;
  if (!IsAsciiDigit(*p)) return false;
  while (IsAsciiDigit(*p)) ++p;
  return _wcsicmp(p, L".dmp") == 0;
}

// 只在启动时跑：崩溃路径上不做文件枚举。
void PruneOldDumps() {
  wchar_t dir[MAX_PATH]{};
  if (!CrashDumpDir(dir, MAX_PATH)) return;
  wchar_t pattern[MAX_PATH]{};
  _snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\*.dmp", dir);

  for (int guard = 0; guard < 16; ++guard) {
    int count = 0;
    FILETIME oldestTime{};
    wchar_t oldest[MAX_PATH]{};
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
      if (!IsOwnCrashDumpName(fd.cFileName)) continue;
      ++count;
      if (oldest[0] == L'\0' || CompareFileTime(&fd.ftLastWriteTime, &oldestTime) < 0) {
        oldestTime = fd.ftLastWriteTime;
        _snwprintf_s(oldest, MAX_PATH, _TRUNCATE, L"%s\\%s", dir, fd.cFileName);
      }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    // 留 kKeep-1 份：清理发生在**下一次崩溃之前**，所以启动时留 2 份、这次再崩一份，
    // 稳态恰好等于 kKeepCrashDumps。直接留 3 份会长期多出 1 份（实测 4 份）。
    if (count <= kKeepCrashDumps - 1) return;
    DeleteFileW(oldest);
  }
}

}  // namespace

void InstallCrashHandler() {
  PruneOldDumps();
  SetUnhandledExceptionFilter(CrashFilter);
}

}  // namespace mf
