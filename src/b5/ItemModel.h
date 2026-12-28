#pragma once
// MacFolder · b5/ItemModel.h
// B5（2026-10-17）· 条目模型的**唯一实现**：拖入 / 拖出 / 排序 / 移除引用 / 撤销共用一套。
//
// 为什么单独抽一层：B5 的六条写路径（外部拖入、内部排序、拖出移动、移除引用、重命名、
//   撤销还原）若各自拼一遍文件夹路径，就会出现"某一条忘了删 owned 副本""某一条 order 留洞"
//   这类分叉。设计-v6 §7.3/§7.9 对 owned 副本的语义要求很具体，实现只做一处、断言只测一处。
//
// 本层**不做 IO**：复制/删除/落盘由调用方（DropTarget / FolderWindow）来做，
//   这样 B5 的判定逻辑可以在没有窗口、没有第二个进程的情况下被穷举测试（b5-test-core）。

#include <cstdint>
#include <string>
#include <vector>

namespace mf { struct FolderConfig; }

namespace mf::b5 {

// ---- 条目来源（设计-v6 §7.9「源文件处置」）----
enum class ItemOrigin {
  External,   // 用户从资源管理器拖进来的实体（.exe 不复制；其余复制进 owned）
  OwnedCopy,  // 已复制进 owned 目录的那份副本
  Imported,   // 其它来源（B6 的镜像模式 / 导入），目前与 External 同处置
};

// 一个条目在**产品内存里**的完整形态。ConfigItem 只存磁盘字段，这里补运行期需要的：
struct Item {
  std::wstring path;         // 生效路径（owned 副本路径 or 原路径）
  std::wstring sourcePath;   // 拖入时的原始路径（.exe 条目 = 与 path 相同；owned 副本 = 副本路径）
  std::wstring display;      // 覆盖名（空 = 用 path 的文件名）
  std::wstring icon;         // 覆盖图标（空 = 从 path 取）
  ItemOrigin origin = ItemOrigin::External;
  bool ownedCopy = false;    // path 指向 owned 目录里的副本？（决定"移除引用"是否连带删文件）
  bool missing = false;      // A7：目标已丢失（灰显）
  // 2026-10-25（P1 修复）：拖入占位的稳定身份。0 = 非占位。
  //   **不进磁盘配置**（ToConfig 忽略）；只用于把异步复制结果对回原占位，
  //   不能再用数组下标 —— 复制期间删除/排序会让下标漂移。
  uint64_t placeholderId = 0;
  // 窗口内唯一，复制完成、改名和重排都保留。只用于本次会话，不写入配置。
  uint64_t itemId = 0;
};

// 显示名：display 非空用它；否则取文件名去掉扩展名（.lnk/.url 去掉，.exe 保留？—— 不留，与桌面观感一致）
std::wstring DisplayNameFor(const Item& it);

// ---- 拖入：源文件处置（设计-v6 §7.9 表格）----
enum class IngestAction {
  AddExeEntry,       // .exe：建条目、**不复制实体**（避免大文件搬运）
  CopyIntoOwned,     // .lnk / .url / 文档：复制进 owned 目录后建条目
  AskFolder,         // 文件夹（且非 .lnk 指向的）：询问"加入为子文件夹 / 忽略"
  Reject,            // 不支持的对象（驱动器根、特殊项、无名字的路径）
};

// 纯函数：按路径决定处置。**不做 IO**，只看扩展名与属性。
//   exists=false 时按扩展名判（拖动中源可能已被搬走，不要让判定依赖 IO 时序）。
IngestAction DecideIngest(const std::wstring& path, bool isDirectory, bool isExeOnDisk);

// owned 副本的目标路径：<ownedRoot>\<序号>-<原文件名>，保证不与既有文件冲突。
//   skip 里的路径视为已占用（重名时递增序号）。纯函数（不查盘），调用方仍要防"盘上已有同名"。
std::wstring PlanOwnedCopyPath(const std::wstring& ownedRoot, const std::wstring& sourcePath,
                               const std::vector<std::wstring>& taken);

// ---- 排序（A11：内部拖动排序）----
// 把 from 位置的条目移动到插入位点，返回新顺序。插入语义与资源管理器一致：
//   to 是"目标条目之间"的缝隙编号（0..n）；若 from < to，实际插入位点为 to-1。
//   越界一律夹取，不抛、不静默丢条目（返回的数组长度必须恒等于 n —— 由断言守护）。
std::vector<Item> MoveItem(const std::vector<Item>& items, int from, int to);

// 由路径集合构造条目（供拖入批量使用；保持给定顺序）
std::vector<Item> BuildItems(const std::vector<std::wstring>& paths);

// ---- 配置互转 ----
// 读：配置里的 items（按 order 已排好）→ 运行期条目。
//   注意 ownedCopy / origin 由 ownedRoot 前缀推断（磁盘格式里不冗余存这两项）。
std::vector<Item> FromConfig(const FolderConfig& cfg, const std::wstring& ownedRoot);
// 写：运行期条目 → 配置（order = 0..n-1）。
void ToConfig(const std::vector<Item>& items, FolderConfig* cfg);

// 判断 path 是否位于 ownedRoot 之下（大小写不敏感、且必须是组件边界，防 "C:\ownedX" 误判）
bool IsUnderRoot(const std::wstring& path, const std::wstring& root);

// A7：判定条目是否失效（不做 IO 的版本：调用方传入 exists）。纯粹为了口径统一。
void RefreshMissing(std::vector<Item>* items);

}  // namespace mf::b5
