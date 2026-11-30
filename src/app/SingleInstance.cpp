#include "app/SingleInstance.h"

#include "common/Log.h"
#include "common/Util.h"

#include <atomic>
#include <thread>

namespace mf {
namespace {

HANDLE g_mutex = nullptr;
std::thread g_pipeThread;
std::atomic<bool> g_pipeRun{false};
HANDLE g_pipeWake = nullptr;   // 用来打断 ConnectNamedPipe 的阻塞

// 2026-11-30 · KI-291：本机（Win11 26100）实测 `CreateNamedPipeW` 一旦带
//   `PIPE_REJECT_REMOTE_CLIENTS` 就直接返回 ERROR_INVALID_PARAMETER(87)
//   ⇒ 服务线程立刻 return ⇒ **整条单实例指令通道根本不存在**。
//   症状不是崩溃而是静默：第二个实例的 show / hide / newfolder / settings / quit 全部丢失
//   （16:39 的日志里就是这一行；同时它也让"优雅退出"只能靠 TerminateProcess）。
//   处置：先按原意带标志建；**只在 87** 时去掉该标志重试一次，并记一条 Warn。
//   远程面仍由 SMB / 命名管道策略兜底；这里不新增任何监听。（不带标志时与 2026-11-01 前一致）
HANDLE CreateServerPipeNamed(const wchar_t* name) {
  const DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | PIPE_REJECT_REMOTE_CLIENTS;
  HANDLE pipe = CreateNamedPipeW(
      name, openMode,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
      1,               // 单实例：只允许一个客户端排队
      4096, 4096,
      0,              // 默认超时
      nullptr);
  if (pipe != INVALID_HANDLE_VALUE) return pipe;

  const DWORD err = GetLastError();
  if (err != ERROR_INVALID_PARAMETER) return pipe;

  static bool warned = false;
  if (!warned) {
    warned = true;
    mf::Log::Warn(L"SingleInstance: PIPE_REJECT_REMOTE_CLIENTS 被系统拒绝(87) → 去掉该标志重建"
                  L"（KI-291）；单实例指令通道恢复正常，远程访问改由系统策略兜底");
  }
  return CreateNamedPipeW(
      name, openMode & ~PIPE_REJECT_REMOTE_CLIENTS,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
      1, 4096, 4096, 0, nullptr);
}

void PipeServerLoop(std::function<void(std::wstring)> cb) {
  while (g_pipeRun) {
    HANDLE pipe = CreateServerPipeNamed(SingleInstance::kPipeName);
    if (pipe == INVALID_HANDLE_VALUE) {
      mf::Log::Error(std::wstring(L"SingleInstance: CreateNamedPipeW 失败 ") + mf::LastErrorText());
      return;
    }

    // 用 overlapped + 可等待事件，才能被 StopServer 打断；否则线程会永久卡在
    //   ConnectNamedPipe 里，进程退出时 join 等不到它（B1 复检：这正是"关不掉"的形状）。
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    BOOL connected = ConnectNamedPipe(pipe, &ov)
                         ? TRUE
                         : (GetLastError() == ERROR_PIPE_CONNECTED);
    if (!connected && GetLastError() == ERROR_IO_PENDING) {
      HANDLE waits[2] = {ov.hEvent, g_pipeWake};
      DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
      if (w == WAIT_OBJECT_0 + 1) {          // 收到停止信号
        CancelIoEx(pipe, &ov);
        if (ov.hEvent) CloseHandle(ov.hEvent);
        CloseHandle(pipe);
        break;
      }
      DWORD dummy = 0;
      connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE);
    }
    if (ov.hEvent) CloseHandle(ov.hEvent);

    if (connected) {
      wchar_t buf[2048]{};
      DWORD read = 0;
      // 2026-10-25（P2）：管道句柄是 FILE_FLAG_OVERLAPPED，ReadFile 不能再传 NULL
      //   OVERLAPPED（微软文档明确说会“错误报告读取完成”）。这里用 overlapped 读，
      //   同时把 g_pipeWake 放进等待集合，StopServer 才能真正打断一个空闲客户端。
      OVERLAPPED rov{};
      rov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
      BOOL rok = FALSE;
      if (rov.hEvent) {
        rok = ReadFile(pipe, buf, sizeof(buf) - sizeof(wchar_t), nullptr, &rov);
        if (!rok && GetLastError() == ERROR_IO_PENDING) {
          HANDLE waits[2] = {rov.hEvent, g_pipeWake};
          const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
          if (w == WAIT_OBJECT_0 + 1) {
            CancelIoEx(pipe, &rov);
          } else if (w == WAIT_OBJECT_0) {
            rok = GetOverlappedResult(pipe, &rov, &read, FALSE);
          }
        } else if (rok) {
          rok = GetOverlappedResult(pipe, &rov, &read, TRUE);
        }
        CloseHandle(rov.hEvent);
      }
      if (rok && read > 0) {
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
  if (g_pipeThread.joinable()) return;   // 幂等：重复调用不得起第二条线程
  g_pipeRun = true;
  g_pipeWake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_pipeThread = std::thread(PipeServerLoop, std::move(onCommand));
}

void SingleInstance::StopServer() {
  if (!g_pipeThread.joinable()) return;
  g_pipeRun = false;
  if (g_pipeWake) SetEvent(g_pipeWake);          // 打断 ConnectNamedPipe 的等待
  g_pipeThread.join();                           // ⚠ 必须 join：否则静态析构 → std::terminate
  if (g_pipeWake) { CloseHandle(g_pipeWake); g_pipeWake = nullptr; }
  mf::Log::Info(L"SingleInstance: 管道服务线程已停止并 join");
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
    const DWORD e = GetLastError();
    // 2026-10-25（P3）：首实例先建 mutex、后建管道；这段窗口期 CreateFile 返回
    //   FILE_NOT_FOUND。旧实现直接失败 ⇒ 第二个实例的 show/newfolder 指令丢失。
    if (e != ERROR_PIPE_BUSY && e != ERROR_FILE_NOT_FOUND) return false;
    if (e == ERROR_FILE_NOT_FOUND) Sleep(50);   // 管道还没建出来，别空转
    else WaitNamedPipeW(kPipeName, 100);
  }
  return false;
}

bool SingleInstance::CreateServerPipeForTest(const std::wstring& name, std::wstring* err) {
  HANDLE h = CreateServerPipeNamed(name.c_str());
  if (h == INVALID_HANDLE_VALUE) {
    if (err) *err = L"CreateNamedPipeW 失败 " + mf::LastErrorText();
    return false;
  }
  CloseHandle(h);
  return true;
}

}  // namespace mf
