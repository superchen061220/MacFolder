#pragma once
// MacFolder · app/SingleInstance.h
// B1：CreateMutexW(L"Global\\MacFolder.SingleInstance") + 命名管道把指令转给首实例。
// 「Global\」前缀：同一用户不同会话（含 RDP）也能互斥；失败时降级到 Local\。

#include <windows.h>

#include <functional>
#include <string>

namespace mf {

class SingleInstance {
 public:
  // 第二个实例：把 cmdline 通过命名管道发给首实例，然后自己退出
  enum class Role { Primary, Secondary };

  static constexpr const wchar_t* kPipeName = L"\\\\.\\pipe\\MacFolder.SingleInstance";
  static constexpr const wchar_t* kMutexName = L"Global\\MacFolder.SingleInstance";

  // 返回 Role；primary 时 hold 住 mutex（进程生命周期）
  static Role Acquire();

  // primary：起一个线程收管道消息，回调给 App
  static void StartServer(std::function<void(std::wstring)> onCommand);

  // secondary：发送一条指令，返回是否送达
  static bool SendToPrimary(const std::wstring& cmd);
};

}  // namespace mf
