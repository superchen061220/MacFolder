#pragma once
// MacFolder · app/Autostart.h
// B6（D4 / A10）：开机自启开关 —— HKCU\...\Run 下**一个**值，默认关闭。
//
// 纪律（设计-v6 §7.10 / D4）：
//   · 默认关；**只有用户显式开启**（settings.autostart = true，B6b 的面板或 --autostart=on）
//     才会写注册表，禁止在首次运行/升级时"顺手"打开；
//   · 值名固定 `MacFolder`，值是**带引号的 exe 全路径**（路径含空格时必须带引号）；
//   · `valueName` 可注入：夹具用独立值名（MacFolder.Selftest）验证，
//     这样跑门禁不会把开发机的真实自启项改坏。
//
// 只写 HKCU（不需要管理员）；不写服务、不写计划任务、不动 HKLM。

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace mf {

struct AutostartSnapshot {
  bool existed = false;
  DWORD type = REG_SZ;
  std::vector<BYTE> data;
};

struct AutostartCommitResult {
  bool ok = false;
  bool registryFailed = false;
  bool persistFailed = false;
  std::wstring error;
};

class Autostart {
 public:
  static constexpr const wchar_t* kRunKey =
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
  static constexpr const wchar_t* kValueName = L"MacFolder";
  static constexpr const wchar_t* kSelftestValueName = L"MacFolder.Selftest";

  // 当前 exe 的自启命令行（"\"C:\…\MacFolder.exe\""）
  static std::wstring CurrentCommand();

  // 查询：该值存在**且**等于当前 exe 的命令行才算启用（换过安装路径要重新写）
  static bool IsEnabled(const std::wstring& valueName = kValueName, std::wstring* rawValue = nullptr);

  // 读取/恢复指定值的原始注册表快照（用于落盘失败时无损还原旧路径或带参命令）
  static bool ReadSnapshot(AutostartSnapshot* out, std::wstring* err = nullptr,
                           const std::wstring& valueName = kValueName);
  static bool RestoreSnapshot(const AutostartSnapshot& snap, std::wstring* err = nullptr,
                              const std::wstring& valueName = kValueName);

  // 写/删注册表值。on=false 时删除本程序的值（不存在不算失败）。
  static bool SetEnabled(bool on, std::wstring* err = nullptr,
                         const std::wstring& valueName = kValueName);

  // 自启开关与配置落盘的事务协同：
  //   1. 只读降级态（!allowSave）禁止触碰注册表，直接返回 persistFailed；
  //   2. 先捕获注册表原始快照并应用变更，失败则不落盘、返回 registryFailed；
  //   3. 再执行 persistFn 落盘；若落盘失败则按原始快照无损恢复（不误删旧路径/带参命令）。
  static AutostartCommitResult ApplyWithPersist(
      bool allowSave, bool wantEnabled, const std::function<bool()>& persistFn,
      const std::function<bool(AutostartSnapshot*, std::wstring*)>& snapshotFn = {},
      const std::function<bool(bool, std::wstring*)>& setEnabledFn = {},
      const std::function<bool(const AutostartSnapshot&, std::wstring*)>& restoreFn = {});
};

}  // namespace mf
