#include "app/SingleInstance.h"

#include "common/Log.h"
#include "common/Util.h"

#include <thread>

namespace mf {
namespace {

HANDLE g_mutex = nullptr;
std::thread g_pipeThread;
bool g_pipeRun = false;

void PipeServerLoop(std::function<void(std::wstring)> cb) {
  while (g_pipeRun) {
    HANDLE pipe = CreateNamedPipeW(
        SingleInstance::kPipeName,
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1,               // 单实例：只允许一个客户端排队
        4096, 4096,
        0,              // 默认超时
        nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
      mf::Log::Error(std::wstring(L"SingleInstance: CreateNamedPipeW 失败 ") + mf::LastErrorText());
      return;
    }
    BOOL connected = ConnectNamedPipe(pipe, nullptr)
                         ? TRUE
                         : (GetLastError() == ERROR_PIPE_CONNECTED);
    if (connected) {
      wchar_t buf[2048]{};
      DWORD read = 0;
      if (ReadFile(pipe, buf, sizeof(buf) - sizeof(wchar_t), &read, nullptr) && read > 0) {
        buf[read / sizeof(wchar_t)] = L'\0';
        if (cb) cb(buf);
      }
      FlushFileBuffers(pipe);
      DisconnectNamedPipe(pipe);
    }
    CloseHandle(pipe);
  }
}

}  // namespace

SingleInstance::Role SingleInstance::Acquire() {
  // 先试 Global 前缀（跨会话互斥）；若因权限失败，降级到 Local 前缀
  HANDLE h = CreateMutexW(nullptr, TRUE, kMutexName);
  if (!h) {
    h = CreateMutexW(nullptr, TRUE, L"Local\\MacFolder.SingleInstance");
  }
  if (!h) {
    mf::Log::Error(L"SingleInstance: CreateMutexW 失败");
    return Role::Primary;  // 无法判定时按 primary 走，至少能启动
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    CloseHandle(h);
    return Role::Secondary;
  }
  g_mutex = h;  // 故意不关：持有到进程退出
  return Role::Primary;
}

void SingleInstance::StartServer(std::function<void(std::wstring)> onCommand) {
  g_pipeRun = true;
  g_pipeThread = std::thread(PipeServerLoop, std::move(onCommand));
}

bool SingleInstance::SendToPrimary(const std::wstring& cmd) {
  // 等首实例把管道建出来（最多 ~1.5s）
  for (int i = 0; i < 30; ++i) {
    HANDLE pipe = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              0, nullptr);
    if (pipe != INVALID_HANDLE_VALUE) {
      DWORD written = 0;
      BOOL ok = WriteFile(pipe, cmd.data(), (DWORD)(cmd.size() * sizeof(wchar_t)), &written, nullptr);
      FlushFileBuffers(pipe);
      CloseHandle(pipe);
      return ok && written == cmd.size() * sizeof(wchar_t);
    }
    if (GetLastError() != ERROR_PIPE_BUSY) return false;
    WaitNamedPipeW(kPipeName, 100);
  }
  return false;
}

}  // namespace mf
