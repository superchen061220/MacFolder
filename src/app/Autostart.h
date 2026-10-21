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

#include <string>

namespace mf {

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

  // 写/删注册表值。on=false 时删除本程序的值（不存在不算失败）。
  static bool SetEnabled(bool on, std::wstring* err = nullptr,
                         const std::wstring& valueName = kValueName);
};

}  // namespace mf
