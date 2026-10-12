#pragma once
// MacFolder · common/CmdLine.h
// B1：把命令行拆成「开关 + 键值」，探针与自测全部走这里。
// 纪律：所有 `--probe-*` / `--test-*` 都是**程序内 API 驱动**，不注入真实键鼠（设计-v4 附录 C）。

#include <string>
#include <string_view>
#include <vector>

namespace mf {

struct CmdLine {
  // 形如 --probe-desktop-layer 或 --log-dir=xxx
  std::vector<std::wstring> switches;                 // 原始开关（去参数）
  std::vector<std::pair<std::wstring, std::wstring>> kv;  // 键值对（无值的键值为空）

  static CmdLine Parse(std::wstring_view cmdline);

  bool Has(std::wstring_view name) const;
  // 取键值；不存在时返回 def
  std::wstring Get(std::wstring_view name, std::wstring_view def = L"") const;

  // 便捷：是否要退出（探针跑完就退，不进消息循环）
  bool IsProbeRun() const;
};

}  // namespace mf
