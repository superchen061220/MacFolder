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

  // primary：停服务线程并 **join**。
  //   ⚠ 必须在进程退出前调用：管道线程是全局 std::thread，若退出时仍 joinable，
  //   其静态析构会走 std::terminate → abort（实测退出码 0xC0000409）。
  //   B1 复检发现：此前从无调用点，所以"正常关闭"其实一直是崩溃退出。
  static void StopServer();

  // secondary：发送一条指令，返回是否送达
  static bool SendToPrimary(const std::wstring& cmd);

  // 门禁用（KI-291）：用**自定义名字**跑一遍"建服务管道"的同一条实现（含
  //   PIPE_REJECT_REMOTE_CLIENTS 被系统拒绝时的回落）。返回 true = 拿到了有效句柄（已关闭）。
  //   为什么不直接测 kPipeName：产品已在运行时该名字必然被占（maxInstances=1），
  //   门禁不能因为"用户正开着挂件"就红。
  static bool CreateServerPipeForTest(const std::wstring& name, std::wstring* err);
};

}  // namespace mf
