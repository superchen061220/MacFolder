// MacFolder · shell/LaunchService.cpp
// B2′ 实现。要点：
//  · SEE_MASK_NOCLOSEPROCESS + 关闭 hProcess：拿到可等待句柄，供 --test-launch 做进程快照
//  · 失败分支（设计-v4 §7.4）：ERROR_FILE_NOT_FOUND / ERROR_ACCESS_DENIED 等给出提示文案，不崩
//  · admin=true → see.lpVerb = L"runas"；拒绝提升（用户点取消）按失败分支处理（ERROR_CANCELLED）

#include "shell/LaunchService.h"

#include <shellapi.h>

#include "common/Log.h"
#include "common/Util.h"

#pragma comment(lib, "shell32.lib")

namespace mf {
namespace {

}  // namespace

// 失败码 → 提示文案（公开：供探针做无副作用的单元断言，见 LaunchService.h 的说明）
std::wstring LaunchService::HintForError(DWORD err) {
  switch (err) {
    case ERROR_FILE_NOT_FOUND: return L"目标不存在或已被移动";
    case ERROR_PATH_NOT_FOUND: return L"路径不存在";
    case ERROR_ACCESS_DENIED:  return L"没有权限执行该目标";
    case ERROR_CANCELLED:      return L"已取消（用户拒绝了管理员授权）";
    case ERROR_NO_ASSOCIATION: return L"该文件类型没有关联的打开方式";
    case ERROR_SHARING_VIOLATION: return L"目标正被占用";
    default:                   return L"启动失败（错误码 " + std::to_wstring(err) + L"）";
  }
}

LaunchResult LaunchService::Launch(const std::wstring& target, const std::wstring& args,
                                   const std::wstring& workDir, bool admin) {
  LaunchResult r;
  double t0 = NowMs();

  SHELLEXECUTEINFOW see{};
  see.cbSize = sizeof(see);
  // 设计-v4 §7.4 要求 `SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_INVOKEIDLIST`。
  // ⚠ KI-071 修正（2026-10-14）：
  //   · 原写 `SEE_MASK_FLAG_DDEWAIT` —— 该宏在 shellapi.h 里就是
  //     `#define SEE_MASK_FLAG_DDEWAIT SEE_MASK_NOASYNC`（**同一个值 0x100**，只是旧名）。
  //     所以它**不是功能缺陷**，但 SDK 注释明确 "Use SEE_MASK_NOASYNC instead"；
  //     现值并不变化，只是改用契约点名的名字（可读性 + 与设计文档对齐）。
  //   · 真正缺的是 `SEE_MASK_INVOKEIDLIST`（契约明文要求）—— 本次补上：
  //     它启用基于 IContextMenu 的动词解析，使 `runas` 等动词对**所有**外壳项
  //     （含 `.lnk`/虚拟项）都能正确解析，而不仅是最简单的 open 路径。
  //   · `SEE_MASK_FLAG_NO_UI`：失败不弹系统错误对话框（用户实测截图：坏目标会弹
  //     "Windows 找不到文件"打断操作）→ 失败改走 GetLastError + failureHint 分支。
  see.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_INVOKEIDLIST |
              SEE_MASK_FLAG_NO_UI | SEE_MASK_UNICODE;
  see.lpVerb = admin ? L"runas" : L"open";
  see.lpFile = target.c_str();
  see.lpParameters = args.empty() ? nullptr : args.c_str();
  see.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
  // SW_SHOWNORMAL 会让 100 连发的 cmd 窗口级联堆积（实测句柄等待 10s 超时 100/100）；
  // 产品语义"启动即正常显示"由目标自己的 STARTUPINFO 决定，这里保留 SW_SHOWNORMAL——
  // 分批等待是探针侧的修复（见 ProbeShellServices.cpp），服务层不改。
  see.nShow = SW_SHOWNORMAL;

  // D20：启动后默认不收起 —— 收起决策不在本服务（调用方/挂件层处理），这里不触发任何收起逻辑。
  if (!ShellExecuteExW(&see)) {
    r.lastError = GetLastError();
    r.failureHint = HintForError(r.lastError);
    r.ms = NowMs() - t0;
    Log::Warn(L"LaunchService: 启动失败 err=" + std::to_wstring(r.lastError) + L" (" + r.failureHint +
              L") — " + target);
    return r;
  }
  r.ok = true;
  r.elevated = admin;
  if (see.hProcess) {
    r.pid = GetProcessId(see.hProcess);
    // 句柄交调用方（测试快照要 WaitForSingleObject 而非事后 OpenProcess(pid)：
    //   PID 复用会查到无关新进程 —— B2′ 实测 leftAlive=97~100 全是假阳性）。
    //   产品路径（RunApp）用完记得 CloseHandle；探针同。
    r.process = see.hProcess;
  }
  r.ms = NowMs() - t0;
  return r;
}

}  // namespace mf
