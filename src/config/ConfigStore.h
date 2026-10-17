#pragma once
// MacFolder · config/ConfigStore.h
// B1 范围（刻意收窄）：只写「位置最小配置」—— schema 2 的 positions 映射 + lastMonitor。
// **B5 扩围（2026-10-17）**：补 `items[]` 的读写（A2/A11/A14/A15 的"落盘正确"都挂在它上面，
//   见 B5 卡「落盘顺序」与设计-v6 §7.1）。**刻意仍然不做**、留给 B6 的：
//   · `settings` 全字段（KI-038）· `schema 1→2` 迁移（KI-032）· 多文件夹 `folders[]`。

#include <string>
#include <vector>

#include <windows.h>

namespace mf {

struct Position {
  int x = 0;
  int y = 0;
};

// B5：一个条目。字段对齐设计-v6 §7.1 的 `items[]` 元素：
//   { "path": "…", "order": 0, "display": "", "icon": "" }
//   注：磁盘上 **`order` 是权威顺序**（A11「顺序落盘正确」按它判），`items` 数组顺序只用于
//   稳定输出；两者在 Save 时由 `NormalizeItems()` 强制一致（order = 0..n-1，数组按 order 排）。
struct ConfigItem {
  std::wstring path;      // 条目指向的路径（.exe / .lnk / .url / 文档 / owned 副本）
  int order = 0;          // 顺序（0 起，连续无洞）
  std::wstring display;   // 覆盖显示的标题（空 = 用文件名）
  std::wstring icon;      // 覆盖图标路径（空 = 从 path 取）
};

// B1 的配置模型：单文件夹 + 每显示器位置（+ B5 的条目表）
struct MiniConfig {
  int schema = 2;
  std::wstring id = L"g-01";
  std::wstring name = L"程序文件夹";
  // B4k（D23）：收起态块底部标签（用户可自定义；空 = 不显示标签）。
  //   默认「文件夹」——与用户截图观感一致（块下有名字）。--label=xxx 可覆盖。
  std::wstring label = L"文件夹";
  std::wstring lastMonitor;                       // \\.\DISPLAY1
  std::vector<std::pair<std::wstring, Position>> positions;  // (monitor-id, pos)
  // B5：条目表。**空 vector = 未配置**（沿用 B1 的代码内置条目，见 main.cpp）；
  //   一旦配置里出现过 items（哪怕是显式的空数组），`hasItems = true` 表示"以配置为准"。
  std::vector<ConfigItem> items;
  bool hasItems = false;
};

// B5：把 items 规范化到"order = 0..n-1、数组按 order 升序、order 相同时保持原相对次序"。
//   纯函数（无 IO），供 Save 与测试共用 —— 断言与产品走**同一份实现**（KI-102 纪律）。
void NormalizeItems(MiniConfig* cfg);

class ConfigStore {
 public:
  // 数据根：%APPDATA%\MacFolder\（D8）；portable 归 B6
  static std::wstring DefaultRoot();

  // 读：文件不存在 → 返回默认（不算错误）；JSON 坏 → 返回 false 并在 err 里给位置
  //   B5 起：若调用方已**显式**设置过 `path`，Load 尊重它（夹具要能指向独立工作目录）；
  //   未设置时仍回落到 %APPDATA%\MacFolder\folders.json（B1 语义不变）。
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
