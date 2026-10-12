#include <windows.h>

#include <cstdio>
#include <thread>

#include "common/Log.h"

using namespace mf;

// 全局 std::thread —— 完全复刻 src/app/SingleInstance.cpp 的形状：
//   namespace { std::thread g_pipeThread; }
// 它在进程退出时由静态析构函数处理；若仍 joinable → std::terminate → abort。
std::thread g_pipeThread;

void Loop() {
  // 复刻 PipeServerLoop 的阻塞点：一直等连接，直到进程被杀
  for (;;) {
    HANDLE p = CreateNamedPipeW(L"\\\\.\\pipe\\MfRecheck.Loop",
                                PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0,
                                nullptr);
    if (p == INVALID_HANDLE_VALUE) return;
    ConnectNamedPipe(p, nullptr);
    CloseHandle(p);
  }
}

int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);
  Log::Info(L"===== 复检夹具 test-threadexit 开始 =====");
  Log::Info(L"场景 1：起一个永不结束的全局线程，然后 main 正常 return 0");
  g_pipeThread = std::thread(Loop);
  Sleep(300);
  Log::Info(L"main 即将 return 0（若进程以 0xC0000409 结束，即证明机制成立）");
  Log::Shutdown();
  return 0;   // ← 正常返回
}
