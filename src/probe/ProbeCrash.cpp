// MacFolder · src/probe/ProbeCrash.cpp
// 2026-10-30（KI-263）：崩溃 minidump 的守护探针。
//
// 为什么单独一支而不是塞进 --test-crash：
//   `--test-crash` 测的是 A5「强杀 10 次后配置零丢失」，被 TerminateProcess 杀掉的进程**不会**
//   走 UnhandledExceptionFilter ⇒ 它结构上测不到 dump。两件事必须分开守。
//
// 判据（3 条）：
//   ① 子进程退出码 = 0xC0000005（证明它真的死于异常，而不是提前 return）；
//   ② 目录里出现了 .dmp（证明 CrashHandler 被触发了）；
//   ③ 文件头是 "MDMP" 且 > 8KB（证明不是空文件/半截文件）。

#include <windows.h>

#include <cstdio>
#include <fstream>
#include <string>

#include "common/Log.h"
#include "probe/Probes.h"

namespace mf {
namespace {

int g_checks = 0;
int g_fails = 0;
std::wstring g_report;

void Report(bool ok, const wchar_t* name, const std::wstring& detail) {
  ++g_checks;
  if (!ok) ++g_fails;
  std::wstring line = std::wstring(ok ? L"OK   " : L"FAIL ") + name + L"  " + detail;
  Log::Info(L"crashdump: " + line);
  g_report += line + L"\n";
}

std::wstring Join(const std::wstring& a, const wchar_t* b) {
  if (a.empty()) return b;
  return a + (a.back() == L'\\' ? L"" : L"\\") + b;
}

// 找目录里最新的 .dmp（按 LastWriteTime）
bool NewestDump(const std::wstring& dir, std::wstring* out, unsigned long long* sizeBytes) {
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((dir + L"\\*.dmp").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return false;
  FILETIME newest{};
  std::wstring best;
  do {
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    if (best.empty() || CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) {
      newest = fd.ftLastWriteTime;
      best = Join(dir, fd.cFileName);
      if (sizeBytes)
        *sizeBytes = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    }
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  if (best.empty()) return false;
  *out = best;
  return true;
}

}  // namespace

int RunTestCrashDump(const std::wstring& outDir) {
  CreateDirectoryW(outDir.c_str(), nullptr);
  // 每次都清空：否则"上一轮的 dump"会被当成本轮的产物（假绿的最常见来源）
  {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((outDir + L"\\*.dmp").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
      do {
        DeleteFileW(Join(outDir, fd.cFileName).c_str());
      } while (FindNextFileW(h, &fd));
      FindClose(h);
    }
  }

  // B13-01：混放 4 份本程序历史转储与 2 份非本程序 .dmp（旧时间戳），
  // 供子进程启动时 PruneOldDumps() 验证：只裁剪本程序转储，绝不误删外部 .dmp。
  auto seedOldDump = [&](const wchar_t* name, WORD sec) {
    const std::wstring p = Join(outDir, name);
    HANDLE hf = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    const char body[] = "seed";
    DWORD written = 0;
    WriteFile(hf, body, sizeof(body) - 1, &written, nullptr);
    SYSTEMTIME st{};
    st.wYear = 2026;
    st.wMonth = 1;
    st.wDay = 1;
    st.wSecond = sec;
    FILETIME ft{};
    SystemTimeToFileTime(&st, &ft);
    SetFileTime(hf, &ft, &ft, &ft);
    CloseHandle(hf);
    return true;
  };
  const wchar_t* const ownSeeds[4] = {
      L"MacFolder-20260101-000001-p1.dmp",
      L"MacFolder-20260101-000002-p2.dmp",
      L"MacFolder-20260101-000003-p3.dmp",
      L"MacFolder-20260101-000004-p4.dmp",
  };
  const wchar_t* const foreignSeeds[2] = {L"other.dmp", L"MacFolder-bad.dmp"};
  for (int i = 0; i < 4; ++i) seedOldDump(ownSeeds[i], static_cast<WORD>(i + 1));
  seedOldDump(foreignSeeds[0], 0);
  seedOldDump(foreignSeeds[1], 0);

  // 只清理子进程的日志，清理失败时不能让旧哨兵造成假绿。
  const auto logDir = Join(outDir, L"crash-logs");
  CreateDirectoryW(logDir.c_str(), nullptr);
  const DWORD attrs = GetFileAttributesW(logDir.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
      (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return 2;
  const auto visitLogs = [&](auto visit) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(Join(logDir, L"*.log").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    bool ok = true;
    do {
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
          !visit(Join(logDir, fd.cFileName))) ok = false;
    } while (FindNextFileW(h, &fd));
    ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(h);
    return ok;
  };
  if (!visitLogs([](const auto& path) { return DeleteFileW(path.c_str()); })) return 2;

  // 子进程继承本进程环境 ⇒ 只需在这里设一次
  SetEnvironmentVariableW(L"MF_CRASH_DUMP_DIR", outDir.c_str());

  wchar_t exe[MAX_PATH]{};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring cmd = std::wstring(L"\"") + exe + L"\" --crash-test --log-dir=\"" + logDir + L"\"";

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    Report(false, L"起子进程", L"CreateProcess 失败 err=" + std::to_wstring(GetLastError()));
    std::ofstream((outDir + L"\\crashdump-report.txt").c_str(), std::ios::binary)
        << "checks=" << g_checks << " fail=" << g_fails << "\n";
    return 2;
  }
  WaitForSingleObject(pi.hProcess, 30000);
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);

  // ① 退出码：RaiseException(0xC0000005) 无人处理 ⇒ 进程以该码终止
  wchar_t hexCode[16]{};
  _snwprintf_s(hexCode, 16, _TRUNCATE, L"%08X", code);
  Report(code == 0xC0000005u, L"子进程死于 ACCESS_VIOLATION",
         std::wstring(L"exit=0x") + hexCode);

  std::wstring dump;
  unsigned long long size = 0;
  const bool found = NewestDump(outDir, &dump, &size);
  // ② 必须有 dump
  Report(found, L"崩溃后产出了 .dmp", found ? dump : L"目录里没有 .dmp");

  // ③ 文件头 + 大小
  bool magicOk = false;
  if (found) {
    std::ifstream f(dump.c_str(), std::ios::binary);
    char head[4]{};
    f.read(head, 4);
    magicOk = (head[0] == 'M' && head[1] == 'D' && head[2] == 'M' && head[3] == 'P');
  }
  Report(magicOk && size > 8192, L"dump 是有效 minidump（MDMP 头 + >8KB）",
         L"magic=" + std::wstring(magicOk ? L"MDMP" : L"bad") + L" size=" +
             std::to_wstring(size));

  // ④ UTF-8 日志中的 ASCII 哨兵可直接按字节匹配。
  bool tailFound = false;
  const bool readOk = visitLogs([&](const auto& path) {
    std::ifstream log(path.c_str(), std::ios::binary);
    std::string line;
    while (std::getline(log, line)) {
      if (line.find("crash-test-buffered-tail") != std::string::npos) tailFound = true;
    }
    return log.eof() && !log.bad();
  });
  Report(readOk && tailFound, L"崩溃前缓冲日志已落盘", L"crash-test-buffered-tail");

  // ⑤ B13-01：启动清理不得误删非本程序 .dmp（即便时间戳最旧）
  const bool foreignKept =
      GetFileAttributesW(Join(outDir, foreignSeeds[0]).c_str()) != INVALID_FILE_ATTRIBUTES &&
      GetFileAttributesW(Join(outDir, foreignSeeds[1]).c_str()) != INVALID_FILE_ATTRIBUTES;
  Report(foreignKept, L"B13-01 启动清理保留非本程序 .dmp",
         L"other.dmp & MacFolder-bad.dmp");

  // ⑥ B13-01：本程序旧转储应仅删最旧两份，加上本次新生成的 1 份共保留 3 份
  const bool oldestPruned =
      GetFileAttributesW(Join(outDir, ownSeeds[0]).c_str()) == INVALID_FILE_ATTRIBUTES &&
      GetFileAttributesW(Join(outDir, ownSeeds[1]).c_str()) == INVALID_FILE_ATTRIBUTES &&
      GetFileAttributesW(Join(outDir, ownSeeds[2]).c_str()) != INVALID_FILE_ATTRIBUTES &&
      GetFileAttributesW(Join(outDir, ownSeeds[3]).c_str()) != INVALID_FILE_ATTRIBUTES;
  int totalDmp = 0;
  {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((outDir + L"\\*.dmp").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
      do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) ++totalDmp;
      } while (FindNextFileW(h, &fd));
      FindClose(h);
    }
  }
  Report(oldestPruned && totalDmp == 5, L"B13-01 仅裁剪本程序旧转储（本程序 3 份 + 外部 2 份）",
         L"totalDmp=" + std::to_wstring(totalDmp));

  std::ofstream rep((outDir + L"\\crashdump-report.txt").c_str(), std::ios::binary);
  if (rep.is_open()) {
    rep << Narrow(g_report);
    rep << "checks=" << g_checks << " fail=" << g_fails << "\n";
  }
  Log::Info(L"crashdump: 结束 checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_fails));
  return g_fails == 0 ? 0 : 2;
}

}  // namespace mf
