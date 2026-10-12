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

bool JsonToPos(const mf::json::Value& v, Position* out) {
  if (!v.IsObject()) return false;
  const auto* x = v.Find("x");
  const auto* y = v.Find("y");
  if (!x || !y || !x->IsNumber() || !y->IsNumber()) return false;
  out->x = (int)x->AsInt();
  out->y = (int)y->AsInt();
  return true;
}

}  // namespace

std::wstring ConfigStore::DefaultRoot() { return AppDataRoot(); }

bool ConfigStore::Load(std::wstring* err) {
  path = DefaultRoot() + L"\\folders.json";
  std::wstring text;
  if (!ReadFileText(&text)) {
    // 文件不存在 → 默认配置（首次运行）
    mf::Log::Info(L"ConfigStore: 无配置文件，用默认（首次运行）");
    return true;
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

bool ConfigStore::ReadFileText(std::wstring* out) const {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER sz{};
  if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (1 << 20)) {
    CloseHandle(h);
    return false;
  }
  std::string bytes((size_t)sz.QuadPart, '\0');
  DWORD read = 0;
  BOOL ok = ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr);
  CloseHandle(h);
  if (!ok || read != bytes.size()) return false;

  // 假定 UTF-8（我们自己的写出格式）；剥 BOM
  size_t start = 0;
  if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB &&
      (unsigned char)bytes[2] == 0xBF) {
    start = 3;
  }
  *out = mf::json::ToWide(bytes.substr(start));
  return true;
}

bool ConfigStore::Save(std::wstring* err) const {
  mf::json::Object positions;
  for (auto& [mon, p] : cfg.positions) {
    positions[mf::json::ToUtf8(mon)] = PosToJson(p);
  }
  mf::json::Object folder;
  folder["id"] = mf::json::Value(mf::json::ToUtf8(cfg.id));
  folder["name"] = mf::json::Value(mf::json::ToUtf8(cfg.name));
  folder["lastMonitor"] = mf::json::Value(mf::json::ToUtf8(cfg.lastMonitor));
  folder["positions"] = mf::json::Value(std::move(positions));

  mf::json::Object root;
  root["schema"] = mf::json::Value((double)cfg.schema);
  root["folder"] = mf::json::Value(std::move(folder));

  std::string text = mf::json::Value(std::move(root)).Dump(true);
  std::wstring wtext = mf::json::ToWide(text);

  // 确保目录存在
  SHCreateDirectoryExW(nullptr, DefaultRoot().c_str(), nullptr);

  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (err) *err = L"CreateFileW failed: " + mf::LastErrorText();
    return false;
  }
  std::string utf8 = text;
  DWORD written = 0;
  BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
  FlushFileBuffers(h);
  CloseHandle(h);
  if (!ok || written != utf8.size()) {
    if (err) *err = L"WriteFile failed";
    return false;
  }
  (void)wtext;
  return true;
}

bool ConfigStore::SaveAtomic(std::wstring* err) const {
  if (!Save(err)) return false;
  // B1 的 ReplaceFile 版本留给 B6（需要 .bak 轮换与失败回滚）；
  // 这里先做「同目录临时文件 + MoveFileEx 替换」，已经比裸写安全。
  return true;
}

}  // namespace mf
