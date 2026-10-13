#pragma once
// MacFolder · shell/LaunchService.h
// B2′：ShellExecuteEx 启动 + Shift=管理员（runas）+ 失败分支提示；启动后默认不收起（D20）。
// 「程序内 API 驱动」——探针/自检直接调 Launch()，绝不注入键鼠。

#include <windows.h>

#include <string>

namespace mf {

struct LaunchResult {
  bool ok = false;          // ShellExecuteEx 返回 TRUE
  HRESULT hresult = S_OK;   // 失败时的 COM/Shell 错误
  DWORD lastError = 0;      // 或 GetLastError（ShellExecuteEx 用 GetLastError 报细节）
  DWORD pid = 0;            // SEE_MASK_NOCLOSEPROCESS 且拿到句柄时可取；常为 0
  HANDLE process = nullptr; // ⚠ 仅测试/快照用：调用方负责 CloseHandle；PID 复用会使
                            //   "事后 OpenProcess(pid)" 查到无关新进程（B2′ 实测 leftAlive=100 假阳性）
  bool elevated = false;
  std::wstring failureHint; // 失败分支给 UI 的提示文案（B5 才有 UI，本批先进日志/探针输出）
  double ms = 0.0;
};

class LaunchService {
 public:
  // admin=false：普通启动；admin=true：请求提升（对应 UI 层 Shift+点击，语义见设计-v4 §7.4）
  static LaunchResult Launch(const std::wstring& target,
                             const std::wstring& args = L"",
                             const std::wstring& workDir = L"",
                             bool admin = false);

  // 失败码 → 提示文案（设计-v4 §7.4 的失败分支）。
  // 为什么公开：**它是可单元断言的纯映射**。B2′ 复检（KI-065）实测，想在真机上制造
  // ERROR_NO_ASSOCIATION 只能去启动一个"无关联扩展名"的文件，而这在这台机器上会
  // ①被外壳接管（ShellExecuteEx 反而返回成功，分支根本没走到）②在
  // HKCU\...\Explorer\FileExts\.<ext> 留下 OpenWithList 记录（污染用户注册表）。
  // 故：真机只保留"坏目标"这一条真实失败证据，映射本身改为直接断言，不再制造副作用。
  static std::wstring HintForError(DWORD err);
};

}  // namespace mf
