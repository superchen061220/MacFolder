#include "b5/ItemModel.h"
#include "config/ConfigStore.h"

#include <shlwapi.h>
#include <windows.h>

#include <algorithm>
#include <filesystem>

#include "common/Util.h"

#pragma comment(lib, "shlwapi.lib")

namespace mf::b5 {
namespace {

const wchar_t* ExtOf(const std::wstring& path) {
  const size_t dot = path.find_last_of(L'.');
  const size_t slash = path.find_last_of(L"\\/");
  if (dot == std::wstring::npos) return L"";
  if (slash != std::wstring::npos && dot < slash) return L"";   // 点在目录名里
  return path.c_str() + dot;
}

bool ExtIs(const std::wstring& path, const wchar_t* a, const wchar_t* b = nullptr) {
  const wchar_t* e = ExtOf(path);
  if (_wcsicmp(e, a) == 0) return true;
  return b && _wcsicmp(e, b) == 0;
}

}  // namespace

std::wstring DisplayNameFor(const Item& it) {
  if (!it.display.empty()) return it.display;
  std::wstring n = FileNameOf(it.path);
  // 去掉扩展名：桌面上的 .lnk 显示为"记事本"而不是"记事本.lnk"（与资源管理器一致）
  const size_t dot = n.find_last_of(L'.');
  if (dot != std::wstring::npos && dot > 0) n.resize(dot);
  return n;
}

IngestAction DecideIngest(const std::wstring& path, bool isDirectory, bool isExeOnDisk) {
  if (path.empty()) return IngestAction::Reject;
  // 特殊项："此电脑"、驱动器根（以 \ 结尾）—— 建不出有意义的条目
  if (path.back() == L'\\' || path.back() == L'/') return IngestAction::Reject;
  if (ExtIs(path, L".exe") || isExeOnDisk) return IngestAction::AddExeEntry;
  // ⚠ 顺序要紧：`.lnk` / `.url` 必须**先于**目录判定。
  //   实测踩到（本夹具第一版）：从资源管理器拖出来的快捷方式，Shell 报的属性里常带
  //   FILE_ATTRIBUTE_DIRECTORY（.lnk 指向目录时尤其明显）⇒ 若先按 isDirectory 分支，
  //   用户拖一个指向文件夹的快捷方式会弹"是否加入为子文件夹"，而 §7.9 要的是
  //   "建条目"（.lnk 一律按文件处置）。
  if (ExtIs(path, L".lnk", L".url")) return IngestAction::CopyIntoOwned;
  if (isDirectory) return IngestAction::AskFolder;
  // 文档 / 图片 / 音视频 …… 一律复制进 owned（§7.9 表格："`.lnk` / `.url` / 文档"）
  return IngestAction::CopyIntoOwned;
}

std::wstring PlanOwnedCopyPath(const std::wstring& ownedRoot, const std::wstring& sourcePath,
                               const std::vector<std::wstring>& taken) {
  const std::wstring base = FileNameOf(sourcePath);
  if (base.empty()) return std::wstring();
  const std::wstring dir = (ownedRoot.empty() || ownedRoot.back() == L'\\') ? ownedRoot
                                                                           : ownedRoot + L"\\";
  if (dir.empty()) return std::wstring();
  for (int n = 0; n < 10000; ++n) {
    std::wstring name = (n == 0) ? base : (std::to_wstring(n) + L"-" + base);
    std::wstring cand = dir + name;
    bool clash = false;
    for (const auto& t : taken) {
      if (_wcsicmp(cand.c_str(), t.c_str()) == 0) { clash = true; break; }
    }
    if (!clash) return cand;
  }
  return std::wstring();
}

std::vector<Item> MoveItem(const std::vector<Item>& items, int from, int to) {
  const int n = (int)items.size();
  std::vector<Item> out = items;
  if (n == 0) return out;
  if (from < 0) from = 0;
  if (from >= n) from = n - 1;
  if (to < 0) to = 0;
  if (to > n) to = n;
  // 插入缝隙 → 实际下标：往后拖时，目标缝隙在"移走之后"要减 1
  int dst = (to > from) ? to - 1 : to;
  if (dst < 0) dst = 0;
  if (dst >= n) dst = n - 1;
  if (dst == from) return out;   // 原地不动
  Item moved = out[(size_t)from];
  out.erase(out.begin() + from);
  out.insert(out.begin() + dst, std::move(moved));
  return out;
}

std::vector<Item> BuildItems(const std::vector<std::wstring>& paths) {
  std::vector<Item> v;
  v.reserve(paths.size());
  for (const auto& p : paths) {
    Item it;
    it.path = p;
    it.sourcePath = p;
    v.push_back(std::move(it));
  }
  return v;
}

bool IsUnderRoot(const std::wstring& path, const std::wstring& root) {
  if (path.empty() || root.empty()) return false;
  // 2026-10-25（P2）：原实现只做字符串前缀，`C:\owned\..\..\Windows\a` 会被判为
  //   “在 owned 下”，移除引用时就会把系统文件移走。先用 lexically_normal 消掉
  //   `.`/`..`/重复分隔符，再按组件边界比较；不访问磁盘。
  auto norm = [](const std::wstring& s) -> std::wstring {
    try {
      return ToLower(std::filesystem::path(s).lexically_normal().wstring());
    } catch (...) {
      return ToLower(s);
    }
  };
  std::wstring r = norm(root);
  std::wstring p = norm(path);
  if (r.empty()) return false;
  if (r.back() != L'\\') r += L'\\';
  if (p.size() <= r.size()) return false;
  // 必须是**组件边界**：C:\owned\a 在 C:\owned\ 之下；C:\ownedX\a 不在
  return p.compare(0, r.size(), r) == 0;
}

std::vector<Item> FromConfig(const FolderConfig& cfg, const std::wstring& ownedRoot) {
  std::vector<Item> out;
  out.reserve(cfg.items.size());
  for (const auto& c : cfg.items) {
    Item it;
    it.path = c.path;
    it.sourcePath = c.path;
    it.display = c.display;
    it.icon = c.icon;
    it.ownedCopy = IsUnderRoot(c.path, ownedRoot);
    it.origin = it.ownedCopy ? ItemOrigin::OwnedCopy : ItemOrigin::External;
    out.push_back(std::move(it));
  }
  return out;
}

void ToConfig(const std::vector<Item>& items, FolderConfig* cfg) {
  if (!cfg) return;
  cfg->items.clear();
  cfg->items.reserve(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].placeholderId) continue;
    ConfigItem c;
    c.path = items[i].path;
    c.order = (int)cfg->items.size();
    c.display = items[i].display;
    c.icon = items[i].icon;
    cfg->items.push_back(std::move(c));
  }
  cfg->hasItems = true;
  NormalizeItems(cfg);   // 走**产品同一个**规范化实现（不在这里再写一遍排序）
}

void RefreshMissing(std::vector<Item>* items) {
  if (!items) return;
  for (auto& e : *items) {
    if (e.placeholderId) continue;  // 源文件存在不代表后台副本已就绪
    // 2026-10-25（P2）：网络路径的 GetFileAttributes 可能阻塞数秒；UI 线程刷新
    //   面板时不能把整个窗口卡住。网络项沿用上一次状态（不做同步探测）。
    if (PathIsNetworkPathW(e.path.c_str())) continue;
    const DWORD a = GetFileAttributesW(e.path.c_str());
    e.missing = (a == INVALID_FILE_ATTRIBUTES);
  }
}

}  // namespace mf::b5
