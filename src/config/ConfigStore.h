#pragma once
// MacFolder · config/ConfigStore.h
// B1 范围（刻意收窄）：只写「位置最小配置」—— schema 2 的 positions 映射 + lastMonitor。
// 完整 schema（settings 全字段 / items / 迁移 1→2）归 B6；本版不得越界。

#include <string>
#include <vector>

#include <windows.h>

namespace mf {

struct Position {
  int x = 0;
  int y = 0;
};

// B1 的配置模型：单文件夹 + 每显示器位置
struct MiniConfig {
  int schema = 2;
  std::wstring id = L"g-01";
  std::wstring name = L"程序文件夹";
  std::wstring lastMonitor;                       // \\.\DISPLAY1
  std::vector<std::pair<std::wstring, Position>> positions;  // (monitor-id, pos)
};

class ConfigStore {
 public:
  // 数据根：%APPDATA%\MacFolder\（D8）；portable 归 B6
  static std::wstring DefaultRoot();

  // 读：文件不存在 → 返回默认（不算错误）；JSON 坏 → 返回 false 并在 err 里给位置
  bool Load(std::wstring* err = nullptr);
  bool Save(std::wstring* err = nullptr) const;

  // 原子写：临时文件 + ReplaceFile（设计-v4 §7.1）；保留 .bak
  bool SaveAtomic(std::wstring* err = nullptr) const;

  MiniConfig cfg;
  std::wstring path;  // 完整文件路径

 private:
  // 不叫 ReadFile：那是 Win32 API 名，会与 ::ReadFile 冲突（B1 实测踩过）
  bool ReadFileText(std::wstring* out) const;
};

}  // namespace mf
