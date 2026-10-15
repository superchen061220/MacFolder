#include "config/ConfigStore.h"

#include "common/Json.h"
#include "common/Log.h"
#include "common/Util.h"

#include <knownfolders.h>
#include <shlobj_core.h>

#pragma comment(lib, "ole32.lib")

namespace mf {
namespace {

std::wstring AppDataRoot() {
  PWSTR raw = nullptr;
  std::wstring out = L"%APPDATA%\\MacFolder";
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) && raw) {
    out = std::wstring(raw) + L"\\MacFolder";
    CoTaskMemFree(raw);
  }
  return out;
}

mf::json::Value PosToJson(const Position& p) {
  mf::json::Object o;
  o["x"] = mf::json::Value((double)p.x);
  o["y"] = mf::json::Value((double)p.y);
  return mf::json::Value(std::move(o));
}

// 坐标范围收敛：JSON 里的数字是 double，直接 (int) 转换在越界（如 1e300）时是 UB ——
//   实测（B1 复检）：`{"x":1e300}` 会静默变成 (0,0)，即窗口下次启动跑到桌面左上角，
//   而配置本身"看起来是好的"。这里改成**显式 clamp + 记录**，不制造"沉默的错误坐标"。
constexpr int kCoordAbsMax = 100000;   // 远超任何真实多屏布局，又远在 int 范围内

int ClampCoord(double v, bool* clamped) {
  if (!(v == v)) {                 // NaN
    if (clamped) *clamped = true;
    return 0;
  }
  if (v > (double)kCoordAbsMax) { if (clamped) *clamped = true; return kCoordAbsMax; }
  if (v < -(double)kCoordAbsMax) { if (clamped) *clamped = true; return -kCoordAbsMax; }
  return (int)v;
}

bool JsonToPos(const mf::json::Value& v, Position* out) {
  if (!v.IsObject()) return false;
  const auto* x = v.Find("x");
  const auto* y = v.Find("y");
  if (!x || !y || !x->IsNumber() || !y->IsNumber()) return false;
  bool cx = false, cy = false;
  out->x = ClampCoord(x->AsNumber(), &cx);
  out->y = ClampCoord(y->AsNumber(), &cy);
  if (cx || cy) {
    mf::Log::Warn(std::wstring(L"ConfigStore: 坐标越界已收敛 (") + std::to_wstring(out->x) + L"," +
                  std::to_wstring(out->y) + L")（原值 x=" + std::to_wstring(x->AsNumber()) +
                  L" y=" + std::to_wstring(y->AsNumber()) + L"）");
  }
  return true;
}

}  // namespace

std::wstring ConfigStore::DefaultRoot() { return AppDataRoot(); }

bool ConfigStore::Load(std::wstring* err) {
  path = DefaultRoot() + L"\\folders.json";
  std::wstring text;
  ReadResult rr = ReadFileText(&text);
  if (rr == ReadResult::Missing) {
    // 文件不存在 → 默认配置（首次运行）
    mf::Log::Info(L"ConfigStore: 无配置文件，用默认（首次运行）");
    return true;
  }
  if (rr == ReadResult::Unreadable) {
    // ⚠ B1 复检实测：原先"读不到"与"不存在"都返回 true + 空文本，于是
    //   · >1MiB 的配置、被独占锁住的配置、读权限被拒的配置
    //   都会被**当成首次运行**，接着用默认值覆盖用户配置 —— 静默数据丢失。
    //   现在明确区分：不可读 = 失败（调用方走"用默认继续但**不要覆盖落盘**"的路径）。
    if (err) *err = mf::LastErrorText();
    mf::Log::Error(std::wstring(L"ConfigStore: 配置文件存在但无法读取（不视为首次运行）: ") +
                   mf::LastErrorText());
    return false;
  }
  if (rr == ReadResult::TooLarge) {
    if (err) *err = L"配置文件超过 1 MiB 上限";
    mf::Log::Error(L"ConfigStore: 配置文件超过 1 MiB 上限，拒绝解析（不覆盖）");
    return false;
  }
  if (rr == ReadResult::Empty) {
    if (err) *err = L"配置文件为空";
    mf::Log::Error(L"ConfigStore: 配置文件为空（不视为首次运行，不覆盖）");
    return false;
  }

  std::string utf8 = mf::json::ToUtf8(text);
  mf::json::Value root;
  std::string jerr;
  if (!mf::json::Parse(utf8, &root, &jerr)) {
    if (err) *err = mf::json::ToWide(jerr);
    mf::Log::Error(std::wstring(L"ConfigStore: JSON 解析失败: ") + mf::json::ToWide(jerr));
    return false;
  }
  if (!root.IsObject()) {
    if (err) *err = L"root is not an object";
    return false;
  }

  // schema 字段：缺失/类型错都按 2 处理（B1 只认 2）
  if (const auto* sc = root.Find("schema"); sc && sc->IsNumber()) {
    cfg.schema = (int)sc->AsInt();
  } else {
    cfg.schema = 2;
  }
  const auto* f = root.Find("folder");
  if (!f || !f->IsObject()) {
    if (err) *err = L"missing 'folder' object";
    return false;
  }
  if (const auto* id = f->Find("id"); id && id->IsString()) cfg.id = mf::json::ToWide(id->AsString());
  if (const auto* nm = f->Find("name"); nm && nm->IsString()) cfg.name = mf::json::ToWide(nm->AsString());
  // B4k：label 字段（缺失 = 保持默认「文件夹」；显式空串 = 关闭标签）
  if (const auto* lb = f->Find("label"); lb && lb->IsString())
    cfg.label = mf::json::ToWide(lb->AsString());
  if (const auto* lm = f->Find("lastMonitor"); lm && lm->IsString())
    cfg.lastMonitor = mf::json::ToWide(lm->AsString());

  cfg.positions.clear();
  if (const auto* ps = f->Find("positions"); ps && ps->IsObject()) {
    for (auto& [k, v] : ps->AsObject()) {
      Position p;
      if (JsonToPos(v, &p)) cfg.positions.emplace_back(mf::json::ToWide(k), p);
    }
  }
  mf::Log::Info(std::wstring(L"ConfigStore: 已载入 ") + std::to_wstring(cfg.positions.size()) +
                L" 个显示器位置");
  return true;
}

ConfigStore::ReadResult ConfigStore::ReadFileText(std::wstring* out) const {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    DWORD e = GetLastError();
    // 只有"确实不存在"才算首次运行；其余（占用/权限）都是不可读
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return ReadResult::Missing;
    return ReadResult::Unreadable;
  }
  LARGE_INTEGER sz{};
  if (!GetFileSizeEx(h, &sz)) {
    CloseHandle(h);
    return ReadResult::Unreadable;
  }
  if (sz.QuadPart <= 0) {
    CloseHandle(h);
    return ReadResult::Empty;
  }
  if (sz.QuadPart > (1 << 20)) {
    CloseHandle(h);
    return ReadResult::TooLarge;
  }
  std::string bytes((size_t)sz.QuadPart, '\0');
  DWORD read = 0;
  BOOL ok = ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr);
  CloseHandle(h);
  if (!ok || read != bytes.size()) return ReadResult::Unreadable;

  // 假定 UTF-8（我们自己的写出格式）；剥 BOM
  size_t start = 0;
  if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB &&
      (unsigned char)bytes[2] == 0xBF) {
    start = 3;
  }
  *out = mf::json::ToWide(bytes.substr(start));
  return ReadResult::Ok;
}

bool ConfigStore::Save(std::wstring* err) const {
  mf::json::Object positions;
  for (auto& [mon, p] : cfg.positions) {
    positions[mf::json::ToUtf8(mon)] = PosToJson(p);
  }
  mf::json::Object folder;
  folder["id"] = mf::json::Value(mf::json::ToUtf8(cfg.id));
  folder["name"] = mf::json::Value(mf::json::ToUtf8(cfg.name));
  folder["label"] = mf::json::Value(mf::json::ToUtf8(cfg.label));   // B4k
  folder["lastMonitor"] = mf::json::Value(mf::json::ToUtf8(cfg.lastMonitor));
  folder["positions"] = mf::json::Value(std::move(positions));

  mf::json::Object root;
  root["schema"] = mf::json::Value((double)cfg.schema);
  root["folder"] = mf::json::Value(std::move(folder));

  std::string text = mf::json::Value(std::move(root)).Dump(true);

  // 确保目录存在
  SHCreateDirectoryExW(nullptr, DefaultRoot().c_str(), nullptr);
  return WriteFileAtomic(path, text, err);
}

bool ConfigStore::WriteFileAtomic(const std::wstring& target, const std::string& utf8,
                                  std::wstring* err) const {
  // ⚠⚠ B1 复检（2026-10-12）实测修复 —— 这是附录 C.2 红线⑤的直接违反项：
  //   原实现 `Save()` 用 **CREATE_ALWAYS 直接截断目标文件**，而 `SaveAtomic()` 只是
  //   `return Save(err)`。头文件注释却写着「原子写：临时文件 + ReplaceFile；保留 .bak」，
  //   函数注释也声称「同目录临时文件 + MoveFileEx 替换，已经比裸写安全」——
  //   **两句都是假的**：既没有临时文件，也没有 MoveFileEx，更没有 .bak。
  //   后果：写一半时进程被杀 / 断电 ⇒ folders.json 被截断损坏 ⇒ 下次启动
  //   位置丢失（正是设计-v4 §2 A5 要防的场景）。
  //   现按红线⑤实现真正的原子写：同目录临时文件 → 写全 + FlushFileBuffers →
  //   MoveFileEx(MOVEFILE_REPLACE_EXISTING|WRITE_THROUGH) 原子替换。
  if (target.empty()) {
    if (err) *err = L"目标路径为空（Save 前需先 Load 以确定路径）";
    return false;
  }

  std::wstring dir = target;
  size_t slash = dir.find_last_of(L"\\/");
  dir = (slash == std::wstring::npos) ? L"." : dir.substr(0, slash);
  wchar_t tmpName[MAX_PATH]{};
  _snwprintf_s(tmpName, _TRUNCATE, L"%s\\folders.json.tmp.%lu", dir.c_str(), GetCurrentProcessId());
  const std::wstring tmp = tmpName;

  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (err) *err = L"临时文件创建失败: " + mf::LastErrorText();
    return false;
  }
  DWORD written = 0;
  BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
  FlushFileBuffers(h);   // 保证内容已落盘，才允许替换
  CloseHandle(h);
  if (!ok || written != utf8.size()) {
    if (err) *err = L"临时文件写入失败";
    DeleteFileW(tmp.c_str());
    return false;
  }

  // 原子替换：MOVEFILE_WRITE_THROUGH 确保替换本身落盘
  if (!MoveFileExW(tmp.c_str(), target.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::wstring e = mf::LastErrorText();
    DeleteFileW(tmp.c_str());   // 不留下垃圾临时文件
    if (err) *err = L"MoveFileEx 替换失败: " + e;
    return false;
  }
  return true;
}

bool ConfigStore::SaveAtomic(std::wstring* err) const {
  // 现在是真原子写了（见 WriteFileAtomic 的说明）。
  // ⚠ Save() 也走这条路，但它要先确定路径 —— 用局部变量，不在 const 方法里改成员。
  std::wstring target = path.empty() ? (DefaultRoot() + L"\\folders.json") : path;

  mf::json::Object positions;
  for (auto& [mon, p] : cfg.positions) {
    positions[mf::json::ToUtf8(mon)] = PosToJson(p);
  }
  mf::json::Object folder;
  folder["id"] = mf::json::Value(mf::json::ToUtf8(cfg.id));
  folder["name"] = mf::json::Value(mf::json::ToUtf8(cfg.name));
  folder["label"] = mf::json::Value(mf::json::ToUtf8(cfg.label));   // B4k
  folder["lastMonitor"] = mf::json::Value(mf::json::ToUtf8(cfg.lastMonitor));
  folder["positions"] = mf::json::Value(std::move(positions));

  mf::json::Object root;
  root["schema"] = mf::json::Value((double)cfg.schema);
  root["folder"] = mf::json::Value(std::move(folder));
  std::string text = mf::json::Value(std::move(root)).Dump(true);

  return WriteFileAtomic(target, text, err);
}

}  // namespace mf
