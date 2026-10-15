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
  // B4k（D23）：收起态块底部标签（用户可自定义；空 = 不显示标签）。
  //   默认「文件夹」——与用户截图观感一致（块下有名字）。--label=xxx 可覆盖。
  std::wstring label = L"文件夹";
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

  // 原子写：同目录临时文件 → 写全 + FlushFileBuffers → MoveFileEx 原子替换。
  //   （B1 复检修正：原实现名为 Atomic、实为 CREATE_ALWAYS 直接截断目标文件，
  //     写一半时进程被杀/断电会损坏 folders.json —— 违反附录 C.2 红线⑤，
  //     也是设计-v4 §2 A5「强杀进程后位置零丢失」要防的场景。）
  bool SaveAtomic(std::wstring* err = nullptr) const;

  MiniConfig cfg;
  std::wstring path;  // 完整文件路径

 private:
  // 读取结果的**四态**（B1 复检修正）：
  //   原先用 bool，"读不到"与"不存在"同归 false → 不可读/超限的配置被当成首次运行，
  //   紧接着 Save 会用默认值覆盖用户配置（静默数据丢失）。
  enum class ReadResult { Ok, Missing, Empty, TooLarge, Unreadable };

  // 不叫 ReadFile：那是 Win32 API 名，会与 ::ReadFile 冲突（B1 实测踩过）
  ReadResult ReadFileText(std::wstring* out) const;

  // 真正的"临时文件 + MoveFileEx 原子替换"实现（附录 C.2 红线⑤）
  bool WriteFileAtomic(const std::wstring& target, const std::string& utf8,
                       std::wstring* err) const;
};

}  // namespace mf
