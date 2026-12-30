#include "config/ConfigStore.h"

#include "common/Hotkey.h"
#include "common/Json.h"
#include "common/Log.h"
#include "common/Util.h"
#include "ui/LayoutEngine.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <knownfolders.h>
#include <shlobj_core.h>

#pragma comment(lib, "ole32.lib")

namespace mf {
namespace {

std::wstring AppDataRoot() {
  PWSTR raw = nullptr;
  std::wstring out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) && raw) {
    out = std::wstring(raw) + L"\\MacFolder";
    CoTaskMemFree(raw);
    return out;
  }
  // 只接受绝对路径，启动目录不参与配置根目录的选择。
  wchar_t buf[32768]{};
  const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, 32768);
  if (n > 0 && n < 32768 && ((n >= 3 && buf[1] == L':' && buf[2] == L'\\') ||
                            (n >= 2 && buf[0] == L'\\' && buf[1] == L'\\')))
    return std::wstring(buf, n) + L"\\MacFolder";
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
    out = std::wstring(raw) + L"\\MacFolder";
    CoTaskMemFree(raw);
    return out;
  }
  return {};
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

// 2026-10-25（P2）：folder id 会被拼进 owned 目录名（DefaultOwnedRoot）；
//   若 id 含路径分隔符/盘符/`.`/`..`，用户配置文件就能把 owned 根指到任意目录。
//   这里只拒绝“能改变路径层级”的字符，普通非 ASCII 名字仍可用。
bool UnsafeFolderId(const std::wstring& id) {
  if (id.empty() || id == L"." || id == L"..") return true;
  for (wchar_t c : id) {
    if (c == L'\\' || c == L'/' || c == L':' || c < 0x20) return true;
  }
  return false;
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

// ---------------------------------------------------------------------------
// B6：settings 的取值校验（设计-v6 §7.1.1 纪律 3）
//   非法值**回落默认**并把原值写进日志 —— 不静默、不抛、不半接受。
// ---------------------------------------------------------------------------
std::wstring DescribeJson(const mf::json::Value* v) {
  if (!v) return L"<缺失>";
  switch (v->type()) {
    case mf::json::Value::Type::Null: return L"null";
    case mf::json::Value::Type::Bool: return v->AsBool() ? L"true" : L"false";
    case mf::json::Value::Type::Number: {
      wchar_t buf[48]{};
      swprintf_s(buf, L"%.10g", v->AsNumber());
      return buf;
    }
    case mf::json::Value::Type::String: return L"\"" + mf::json::ToWide(v->AsString()) + L"\"";
    case mf::json::Value::Type::Array: return L"<array>";
    case mf::json::Value::Type::Object: return L"<object>";
  }
  return L"<?>";
}

std::wstring PickEnum(const mf::json::Value* obj, const char* key, const std::wstring& def,
                      std::initializer_list<const wchar_t*> allowed) {
  if (!obj || !obj->IsObject()) return def;
  const auto* v = obj->Find(key);
  if (!v) return def;
  if (v->IsString()) {
    const std::wstring s = mf::json::ToWide(v->AsString());
    for (const wchar_t* a : allowed) {
      if (s == a) return s;
    }
    mf::Log::Warn(L"ConfigStore: settings." + mf::json::ToWide(key) + L" 非法值 " + DescribeJson(v) +
                  L" → 回落 \"" + def + L"\"（原值已记录，未被静默丢弃）");
    return def;
  }
  mf::Log::Warn(L"ConfigStore: settings." + mf::json::ToWide(key) + L" 类型错误 " + DescribeJson(v) +
                L" → 回落 \"" + def + L"\"");
  return def;
}

bool PickBool(const mf::json::Value* obj, const char* key, bool def) {
  if (!obj || !obj->IsObject()) return def;
  const auto* v = obj->Find(key);
  if (!v) return def;
  if (v->IsBool()) return v->AsBool();
  mf::Log::Warn(L"ConfigStore: settings." + mf::json::ToWide(key) + L" 类型错误 " + DescribeJson(v) +
                L" → 回落 " + (def ? L"true" : L"false"));
  return def;
}

double PickUnit(const mf::json::Value* obj, const char* key, double def) {
  if (!obj || !obj->IsObject()) return def;
  const auto* v = obj->Find(key);
  if (!v) return def;
  if (!v->IsNumber()) {
    mf::Log::Warn(L"ConfigStore: settings." + mf::json::ToWide(key) + L" 类型错误 " + DescribeJson(v) +
                  L" → 回落 " + std::to_wstring(def));
    return def;
  }
  const double n = v->AsNumber();
  if (!(n == n) || n < 0.0 || n > 1.0) {   // NaN / 越界
    mf::Log::Warn(L"ConfigStore: settings." + mf::json::ToWide(key) + L" 越界 " + DescribeJson(v) +
                  L"（合法域 0–1）→ 回落 " + std::to_wstring(def));
    return def;
  }
  return n;
}

std::wstring PickHotkey(const mf::json::Value* obj, const std::wstring& def) {
  if (!obj || !obj->IsObject()) return def;
  const auto* v = obj->Find("hotkey");
  if (!v) return def;
  if (v->IsString()) {
    const std::wstring s = mf::json::ToWide(v->AsString());
    // 字符串 → 与 App 注册走**同一份**解析（common/Hotkey），不在这里另写一套格式规则
    const HotkeySpec spec = ParseHotkey(s);
    if (spec.ok) return FormatHotkey(spec);
    mf::Log::Warn(L"ConfigStore: settings.hotkey 非法 " + DescribeJson(v) +
                  L" → 回落 \"" + def + L"\"（注册侧会用默认键位并提示改键）");
    return def;
  }
  mf::Log::Warn(L"ConfigStore: settings.hotkey 类型错误 " + DescribeJson(v) + L" → 回落 \"" + def + L"\"");
  return def;
}

Settings ParseSettings(const mf::json::Value* obj) {
  Settings s;
  s.theme = PickEnum(obj, "theme", s.theme, {L"dark", L"light", L"auto"});
  s.glassStrength = PickUnit(obj, "glassStrength", s.glassStrength);
  // D67：背景模糊（0–1 → σ）。缺省字段时**不回落到 0**：0 意味着"背后像素原样透上来"，
  //   那是上一版的观感；老配置里没有这个键，升级后应当直接落到新默认（0.6），
  //   而不是把用户的玻璃变成"没模糊"。区间/类型校验沿用 PickUnit（非法值记日志 + 回落）。
  s.backdropBlur = PickUnit(obj, "backdropBlur", s.backdropBlur);
  s.glassOpacity = PickUnit(obj, "glassOpacity", s.glassOpacity);
  s.veilStrength = PickUnit(obj, "veilStrength", s.veilStrength);
  if (obj && obj->IsObject()) {
    if (const auto* g = obj->Find("grid")) {
      if (g->IsString()) {
        const std::wstring raw = mf::json::ToWide(g->AsString());
        GridSpec parsed{};
        if (mf::TryParseGridText(raw, &parsed)) {
          s.grid = mf::FormatGridText(parsed);
        } else {
          mf::Log::Warn(L"ConfigStore: settings.grid 非法 \"" + raw + L"\" → 回落 \"" + s.grid + L"\"");
        }
      } else {
        mf::Log::Warn(L"ConfigStore: settings.grid 类型错误 " + DescribeJson(g) +
                      L" → 回落 \"" + s.grid + L"\"");
      }
    }
  }
  s.windowMode = PickEnum(obj, "windowMode", s.windowMode, {L"zoom", L"fixed"});
  s.collapseAfterLaunch = PickBool(obj, "collapseAfterLaunch", s.collapseAfterLaunch);
  s.hotkey = PickHotkey(obj, s.hotkey);
  // 写而不读（F20 / F13 / F10 缓议预留）：能存能回读，但 B6 不消费。
  s.coexistWarn = PickBool(obj, "coexistWarn", s.coexistWarn);
  s.portable = PickBool(obj, "portable", s.portable);
  s.onboardingDone = PickBool(obj, "onboardingDone", s.onboardingDone);
  s.autostart = PickBool(obj, "autostart", s.autostart);
  // D60：`settings.expand` 已从 schema 删除（D1/D28 的残留，D29 起无消费方）——
  //   旧配置里出现时**忽略并记日志**，不静默丢弃。
  if (obj && obj->IsObject()) {
    if (const auto* ex = obj->Find("expand")) {
      mf::Log::Warn(L"ConfigStore: settings.expand 已按 D60 删除，忽略该字段（原值 " +
                    DescribeJson(ex) + L"）");
    }
  }
  return s;
}

mf::json::Value SettingsToJson(const Settings& s) {
  mf::json::Object o;
  o["theme"] = mf::json::Value(mf::json::ToUtf8(s.theme));
  o["glassStrength"] = mf::json::Value(s.glassStrength);
  o["backdropBlur"] = mf::json::Value(s.backdropBlur);
  o["glassOpacity"] = mf::json::Value(s.glassOpacity);
  o["veilStrength"] = mf::json::Value(s.veilStrength);
  o["grid"] = mf::json::Value(mf::json::ToUtf8(s.grid));
  o["windowMode"] = mf::json::Value(mf::json::ToUtf8(NormalizeWindowMode(s.windowMode, false)));
  o["collapseAfterLaunch"] = mf::json::Value(s.collapseAfterLaunch);
  o["hotkey"] = mf::json::Value(mf::json::ToUtf8(s.hotkey));
  o["coexistWarn"] = mf::json::Value(s.coexistWarn);
  o["portable"] = mf::json::Value(s.portable);
  o["onboardingDone"] = mf::json::Value(s.onboardingDone);
  o["autostart"] = mf::json::Value(s.autostart);
  return mf::json::Value(std::move(o));
}

// ---------------------------------------------------------------------------
// 文件夹解析（schema 2 与 v1 共用同一套字段读取；v1 的 monitor/x/y 在这里被提升）
// ---------------------------------------------------------------------------
void ParseItems(const mf::json::Value* its, FolderConfig* out) {
  out->items.clear();
  out->hasItems = false;
  if (!its) return;
  if (!its->IsArray()) {
    mf::Log::Warn(L"ConfigStore: items 不是数组，按「未配置」处理");
    return;
  }
  out->hasItems = true;
  const auto& arr = its->AsArray();
  for (size_t i = 0; i < arr.size(); ++i) {
    const auto& e = arr[i];
    if (!e.IsObject()) {
      mf::Log::Warn(L"ConfigStore: items[" + std::to_wstring(i) + L"] 不是对象，已跳过");
      continue;
    }
    ConfigItem ci;
    if (const auto* p = e.Find("path"); p && p->IsString()) ci.path = mf::json::ToWide(p->AsString());
    if (ci.path.empty()) {
      mf::Log::Warn(L"ConfigStore: items[" + std::to_wstring(i) + L"] 缺 path，已跳过");
      continue;
    }
    if (const auto* o = e.Find("order"); o && o->IsNumber()) {
      // JSON number → long long 可能超 int；先 clamp 再转换，避免实现定义/溢出。
      const long long v = o->AsInt((long long)i);
      ci.order = (int)std::max<long long>(-1000000, std::min<long long>(1000000, v));
    } else {
      ci.order = (int)i;
    }
    if (const auto* d = e.Find("display"); d && d->IsString()) ci.display = mf::json::ToWide(d->AsString());
    if (const auto* ic = e.Find("icon"); ic && ic->IsString()) ci.icon = mf::json::ToWide(ic->AsString());
    out->items.push_back(std::move(ci));
  }
  NormalizeItems(out);
}

bool ParseFolder(const mf::json::Value& f, FolderConfig* out, bool v1) {
  if (!f.IsObject()) return false;
  if (const auto* id = f.Find("id"); id && id->IsString()) out->id = mf::json::ToWide(id->AsString());
  if (const auto* nm = f.Find("name"); nm && nm->IsString()) out->name = mf::json::ToWide(nm->AsString());
  if (const auto* lb = f.Find("label"); lb && lb->IsString())
    out->label = mf::json::ToWide(lb->AsString());
  if (const auto* lm = f.Find("lastMonitor"); lm && lm->IsString())
    out->lastMonitor = mf::json::ToWide(lm->AsString());

  out->positions.clear();
  if (const auto* ps = f.Find("positions"); ps && ps->IsObject()) {
    for (auto& [k, v] : ps->AsObject()) {
      Position p;
      if (JsonToPos(v, &p)) out->positions.emplace_back(mf::json::ToWide(k), p);
    }
  }
  // v1 的 `monitor` + `x` + `y`：升为 positions[monitor]，并置 lastMonitor（设计-v6 §7.1 迁移表）
  if (out->positions.empty()) {
    const auto* mon = f.Find("monitor");
    const auto* x = f.Find("x");
    const auto* y = f.Find("y");
    if (mon && mon->IsString() && x && x->IsNumber() && y && y->IsNumber()) {
      bool cx = false, cy = false;
      Position p{ClampCoord(x->AsNumber(), &cx), ClampCoord(y->AsNumber(), &cy)};
      const std::wstring m = mf::json::ToWide(mon->AsString());
      out->positions.emplace_back(m, p);
      if (out->lastMonitor.empty()) out->lastMonitor = m;
      if (v1) {
        mf::Log::Info(L"ConfigStore: v1 迁移 —— monitor/x/y → positions[\"" + m + L"\"]");
      }
    }
  }

  // appearance：v1 有 theme（要丢弃并记日志），v2/v3 保留 grid 与可选 windowMode 覆盖
  if (const auto* ap = f.Find("appearance"); ap && ap->IsObject()) {
    if (const auto* g = ap->Find("grid")) {
      if (g->IsString()) {
        const std::wstring raw = mf::json::ToWide(g->AsString());
        out->grid = mf::NormalizeGridText(raw, true);
        if (!raw.empty() && out->grid.empty()) {
          mf::Log::Warn(L"ConfigStore: appearance.grid 非法 \"" + raw + L"\" → 回落跟随全局");
        }
      } else {
        mf::Log::Warn(L"ConfigStore: appearance.grid 类型错误 " + DescribeJson(g) +
                      L" → 回落跟随全局");
      }
    }
    if (const auto* wm = ap->Find("windowMode")) {
      if (wm->IsString()) {
        const std::wstring raw = mf::json::ToWide(wm->AsString());
        out->windowMode = NormalizeWindowMode(raw, true);
        if (!raw.empty() && out->windowMode.empty()) {
          mf::Log::Warn(L"ConfigStore: appearance.windowMode 非法 \"" + raw + L"\" → 回落跟随全局");
        }
      } else {
        mf::Log::Warn(L"ConfigStore: appearance.windowMode 类型错误 " + DescribeJson(wm) +
                      L" → 回落跟随全局");
      }
    }
    // D60：`appearance.expand` 已删除 —— 旧配置里出现时忽略并记日志
    if (const auto* ex = ap->Find("expand")) {
      mf::Log::Warn(L"ConfigStore: appearance.expand 已按 D60 删除，忽略该字段（原值 " +
                    DescribeJson(ex) + L"）");
    }
  }
  (void)v1;   // theme 的提升要"取第一个文件夹"，在 FirstV1Theme() 里统一做（见 Load）
  // 宽容：老文件/手写文件把 grid / windowMode 直接放在文件夹层
  if (out->grid.empty()) {
    if (const auto* g = f.Find("grid")) {
      if (g->IsString()) {
        const std::wstring raw = mf::json::ToWide(g->AsString());
        out->grid = mf::NormalizeGridText(raw, true);
        if (!raw.empty() && out->grid.empty()) {
          mf::Log::Warn(L"ConfigStore: folders[].grid 非法 \"" + raw + L"\" → 回落跟随全局");
        }
      }
    }
  }
  if (out->windowMode.empty()) {
    if (const auto* wm = f.Find("windowMode")) {
      if (wm->IsString()) {
        const std::wstring raw = mf::json::ToWide(wm->AsString());
        out->windowMode = NormalizeWindowMode(raw, true);
        if (!raw.empty() && out->windowMode.empty()) {
          mf::Log::Warn(L"ConfigStore: folders[].windowMode 非法 \"" + raw + L"\" → 回落跟随全局");
        }
      } else {
        mf::Log::Warn(L"ConfigStore: folders[].windowMode 类型错误 " + DescribeJson(wm) +
                      L" → 回落跟随全局");
      }
    }
  }
  // D60：文件夹层的 expand 同样已删除
  if (const auto* ex = f.Find("expand")) {
    mf::Log::Warn(L"ConfigStore: folders[].expand 已按 D60 删除，忽略该字段（原值 " +
                  DescribeJson(ex) + L"）");
  }

  if (const auto* src = f.Find("source"); src && src->IsObject()) {
    if (const auto* m = src->Find("mode"); m && m->IsString())
      out->sourceMode = mf::json::ToWide(m->AsString());
    if (const auto* p = src->Find("path"); p && p->IsString())
      out->sourcePath = mf::json::ToWide(p->AsString());
  }
  ParseItems(f.Find("items"), out);
  return true;
}

// v1 的每文件夹 theme 只有第一个是"权威"的（其余丢弃并记日志）
std::wstring FirstV1Theme(const mf::json::Value& root, size_t* dropped) {
  const mf::json::Value* arr = nullptr;
  const mf::json::Value* single = nullptr;
  if (const auto* fs = root.Find("folders"); fs && fs->IsArray()) arr = fs;
  if (const auto* f = root.Find("folder"); f && f->IsObject()) single = f;
  std::wstring theme;
  if (arr) {
    for (size_t i = 0; i < arr->AsArray().size(); ++i) {
      const auto& f = arr->AsArray()[i];
      const auto* ap = f.Find("appearance");
      const auto* th = ap ? ap->Find("theme") : nullptr;
      if (th && th->IsString()) {
        if (theme.empty()) theme = mf::json::ToWide(th->AsString());
        else ++(*dropped);
      }
    }
  } else if (single) {
    const auto* ap = single->Find("appearance");
    const auto* th = ap ? ap->Find("theme") : nullptr;
    if (th && th->IsString()) theme = mf::json::ToWide(th->AsString());
  }
  return theme;
}

}  // namespace

// ---- 规范化（纯函数）----
void NormalizeItems(FolderConfig* folder) {
  if (!folder) return;
  std::stable_sort(folder->items.begin(), folder->items.end(),
                   [](const ConfigItem& a, const ConfigItem& b) { return a.order < b.order; });
  for (size_t i = 0; i < folder->items.size(); ++i) folder->items[i].order = (int)i;
}

std::wstring NextFolderId(const AppConfig& app) {
  // g-01, g-02 …：取已有 id 里最大的数字 + 1；非 g-NN 形态的 id 不参与编号
  long long maxN = 0;
  for (const auto& f : app.folders) {
    if (f.id.size() > 2 && f.id[0] == L'g' && f.id[1] == L'-') {
      const long long n = _wtoi(f.id.c_str() + 2);
      if (n > maxN) maxN = n;
    }
  }
  // 2026-10-25（P3）：`maxN + 1` 在 int 溢出时是 UB；配置里的超长 id 也可能让
  //   _wtoi 饱和到 INT_MAX。这里夹到安全范围，极端情况下给出可读的 g-99999999。
  if (maxN > 99999998) maxN = 99999998;
  wchar_t buf[32]{};
  swprintf_s(buf, L"g-%02lld", maxN + 1);
  return buf;
}

std::wstring NextFolderName(const AppConfig& app) {
  if (app.folders.empty()) return L"程序文件夹";
  // 新建的第二个起叫「新建文件夹 2」…（1 不写数字，与资源管理器一致）
  int n = (int)app.folders.size() + 1;
  std::wstring candidate = L"新建文件夹" + std::to_wstring(n);
  // 防重名（允许用户把某个文件夹就叫这个名字）
  for (int guard = 0; guard < 1000; ++guard) {
    bool taken = false;
    for (const auto& f : app.folders) {
      if (f.name == candidate) { taken = true; break; }
    }
    if (!taken) break;
    ++n;
    candidate = L"新建文件夹" + std::to_wstring(n);
  }
  return candidate;
}

FolderConfig* FindFolderById(AppConfig& app, const std::wstring& id) {
  // KI-299：id 由 NormalizeAppConfig 保证唯一；线性扫描足够（文件夹是个位数）。
  //   ⚠ 刻意**不**按 index 回落：扩容/顺序变化后 index 不再是可信标识，
  //     而按索引写错的表现是"名字改到了另一个文件夹上"，比崩溃更难查。
  if (id.empty()) return nullptr;
  for (auto& f : app.folders) {
    if (f.id == id) return &f;
  }
  return nullptr;
}

std::wstring NormalizeWindowMode(const std::wstring& value, bool allowEmpty) {
  if (value == L"zoom" || value == L"fixed") return value;
  if (allowEmpty) return L"";
  return L"zoom";
}

std::wstring EffectiveWindowMode(const Settings& settings, const FolderConfig& folder) {
  const std::wstring over = NormalizeWindowMode(folder.windowMode, true);
  if (!over.empty()) return over;
  return NormalizeWindowMode(settings.windowMode, false);
}

bool IsFixedWindowMode(const Settings& settings, const FolderConfig& folder) {
  return EffectiveWindowMode(settings, folder) == L"fixed";
}

void NormalizeAppConfig(AppConfig* app) {
  if (!app) return;
  const std::wstring normGlobalGrid = mf::NormalizeGridText(app->settings.grid, false);
  if (app->settings.grid != normGlobalGrid) {
    mf::Log::Warn(L"ConfigStore: settings.grid 非法 \"" + app->settings.grid +
                  L"\" → 归正为 \"" + normGlobalGrid + L"\"");
    app->settings.grid = normGlobalGrid;
  }
  const std::wstring normGlobalMode = NormalizeWindowMode(app->settings.windowMode, false);
  if (app->settings.windowMode != normGlobalMode) {
    mf::Log::Warn(L"ConfigStore: settings.windowMode 非法 \"" + app->settings.windowMode +
                  L"\" → 归正为 \"" + normGlobalMode + L"\"");
    app->settings.windowMode = normGlobalMode;
  }
  if (app->folders.empty()) {
    // 首次运行 / "空 folders" 对抗输入都收敛到这一条：补一个默认文件夹。
    //   为什么要补而不是报错：用户删光 folders 后程序仍要能启动（不能黑屏），
    //   而"零文件夹"在 UI 上没有任何入口可补救。
    FolderConfig f;
    f.id = L"g-01";
    f.name = L"程序文件夹";
    f.label = L"文件夹";
    app->folders.push_back(std::move(f));
    mf::Log::Warn(L"ConfigStore: folders 为空 → 补默认文件夹 g-01");
  }
  // id / name 补空、id 去重（重复 id 会让两个窗口共用同一份位置与条目）
  for (size_t i = 0; i < app->folders.size(); ++i) {
    FolderConfig& f = app->folders[i];
    if (f.id.empty() || UnsafeFolderId(f.id)) {
      AppConfig prefix = *app;
      prefix.folders.assign(app->folders.begin(), app->folders.begin() + (long)i);
      const std::wstring old = f.id;
      f.id = NextFolderId(prefix);
      if (old.empty()) {
        mf::Log::Warn(L"ConfigStore: folders[" + std::to_wstring(i) + L"] 缺 id → 补 " + f.id);
      } else {
        mf::Log::Warn(L"ConfigStore: folders[" + std::to_wstring(i) + L"] id 不安全(\"" + old +
                      L"\") → 改为 " + f.id);
      }
    }
    if (f.name.empty()) {
      f.name = (i == 0) ? L"程序文件夹" : L"新建文件夹 " + std::to_wstring(i + 1);
      mf::Log::Warn(L"ConfigStore: folders[" + std::to_wstring(i) + L"] 缺 name → 补 " + f.name);
    }
    const std::wstring normFolderGrid = mf::NormalizeGridText(f.grid, true);
    if (f.grid != normFolderGrid) {
      mf::Log::Warn(L"ConfigStore: folders[" + std::to_wstring(i) + L"] grid 非法 \"" +
                    f.grid + L"\" → 回落跟随全局");
      f.grid = normFolderGrid;
    }
    const std::wstring normFolderMode = NormalizeWindowMode(f.windowMode, true);
    if (f.windowMode != normFolderMode) {
      mf::Log::Warn(L"ConfigStore: folders[" + std::to_wstring(i) + L"] windowMode 非法 \"" +
                    f.windowMode + L"\" → 回落跟随全局");
      f.windowMode = normFolderMode;
    }
    for (size_t j = 0; j < i; ++j) {
      if (app->folders[j].id == f.id) {
        AppConfig prefix = *app;
        prefix.folders.assign(app->folders.begin(), app->folders.begin() + (long)i);
        const std::wstring old = f.id;
        f.id = NextFolderId(prefix);
        mf::Log::Warn(L"ConfigStore: folders[" + std::to_wstring(i) + L"] id 重复(" + old +
                      L") → 改为 " + f.id);
        break;
      }
    }
  }
}

std::wstring ConfigStore::DefaultRoot() {
  static const auto root = AppDataRoot();
  return root;
}

FolderConfig* ConfigStore::FindFolder(const std::wstring& id) {
  for (auto& f : cfg.folders) {
    if (f.id == id) return &f;
  }
  return nullptr;
}

FolderConfig& ConfigStore::EnsurePrimaryFolder() {
  NormalizeAppConfig(&cfg);
  return cfg.folders.front();
}

bool ConfigStore::Load(std::wstring* err) {
  // 成功路径必须把上次的失败信息清掉 —— 否则调用方（和门禁的 detail 列）会读到
  // 一条**已经过期的错误**，把"这次成功"读成"这次失败的原因"（B6 门禁实测踩到）。
  if (err) err->clear();
  // B5：只在调用方**没有**指定路径时才回落到默认位置。
  if (path.empty()) path = DefaultRoot() + L"\\folders.json";

  // B6：清理**崩溃遗留**的临时文件（目标文件名.tmp.<pid>）。
  //   为什么能做：单实例互斥保证不会有第二个写者；这些文件只可能来自上一次被强杀的进程。
  //   不清的后果：每次崩溃在数据目录留一个几十 KB 的垃圾，长期看会被误认为"配置文件"。
  {
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir = (slash == std::wstring::npos) ? L"." : dir.substr(0, slash);
    WIN32_FIND_DATAW fd{};
    const auto prefix = mf::FileNameOf(path) + L".tmp.";
    HANDLE hf = FindFirstFileW((path + L".tmp.*").c_str(), &fd);
    if (hf != INVALID_HANDLE_VALUE) {
      do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
          // A5：ReplaceFileW 可能在旧文件改名为 .bak 后被终止。
          // 只在主文件缺失且仍有该写入器的临时文件时恢复，绝不覆盖现有配置。
          const std::wstring_view name(fd.cFileName);
          if (!name.starts_with(prefix) || name.size() == prefix.size() ||
              name.find_first_not_of(L"0123456789", prefix.size()) != std::wstring_view::npos ||
              (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
          if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
              GetLastError() == ERROR_FILE_NOT_FOUND) {
            const auto backup = path + L".bak";
            const DWORD attr = GetFileAttributesW(backup.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES &&
                (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
              if (err) *err = L"配置备份不是普通文件，已停止恢复";
              FindClose(hf);
              return false;
            }
            if (MoveFileExW(backup.c_str(), path.c_str(), 0)) {
              mf::Log::Warn(L"ConfigStore: 替换中断，已恢复上一版配置");
            } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
              if (err) *err = L"恢复配置备份失败: " + mf::LastErrorText();
              FindClose(hf);
              return false;  // 保留现场，允许下次加载重试
            }
          }
          const std::wstring stale = dir + L"\\" + fd.cFileName;
          if (DeleteFileW(stale.c_str())) {
            mf::Log::Warn(L"ConfigStore: 清理崩溃遗留的临时文件 " + stale);
          }
        }
      } while (FindNextFileW(hf, &fd));
      FindClose(hf);
    }
  }

  std::wstring text;
  ReadResult rr = ReadFileText(&text);
  if (rr == ReadResult::Missing) {
    mf::Log::Info(L"ConfigStore: 无配置文件，用默认（首次运行）");
    cfg = AppConfig{};
    NormalizeAppConfig(&cfg);
    return true;
  }
  if (rr == ReadResult::Unreadable) {
    // ⚠ B1 复检实测：原先"读不到"与"不存在"都返回 true + 空文本，于是 >1MiB / 被锁 / 无权限
    //   的配置都会被**当成首次运行**，接着用默认值覆盖用户配置 —— 静默数据丢失。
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

  int schema = 2;
  if (const auto* sc = root.Find("schema"); sc && sc->IsNumber()) {
    // 先按 long long 取，再 clamp 到 int；`1e300` 直接 (int) 是 UB（审查 P2）。
    const long long raw = sc->AsInt(2);
    schema = (int)std::max<long long>(-1000, std::min<long long>(1000, raw));
  } else {
    mf::Log::Warn(L"ConfigStore: 缺 schema 字段 → 按 2 处理");
  }
  if (schema > 3) {
    // 高版本配置：**不得**用本版本覆盖（降级写入会丢掉新字段），明确失败
    if (err) *err = L"配置 schema=" + std::to_wstring(schema) + L" 高于本程序支持的 3";
    mf::Log::Error(L"ConfigStore: 配置 schema 高于本程序支持版本，拒绝载入（不覆盖）");
    return false;
  }

  migratedFromV1_ = false;
  migratedFromV2_ = false;
  migrationBackupPath_.clear();

  const mf::json::Value* foldersV = root.Find("folders");
  const mf::json::Value* singleV = root.Find("folder");

  // schema 0/1 或"没有 folders[] 但有 folder{}"都走同一套读法：
  //   字段级差异（monitor/x/y、appearance.theme）在 ParseFolder/MigrateV1 内部处理。
  const bool v1 = (schema < 2) || (!foldersV && singleV);
  if (schema < 2) {
    // 迁移必须**先备份再写**（设计-v6 §7.1 实现纪律）。备份放在解析成功之后、任何写盘之前。
    // 2026-10-25（P2）：`.bak-v1` 已存在时不能再用 bFailIfExists=TRUE —— 上次迁移
    //   备份成功但写回前崩溃，会让之后每次启动都“拒绝迁移”。已有备份说明原文件已留底，
    //   改用带 pid/tick 的新名字继续迁移，绝不覆盖旧备份。
    std::wstring bak = path + L".bak-v1";
    if (mf::FileExists(bak)) {
      bak = path + L".bak-v1." + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring((unsigned long long)GetTickCount64());
      mf::Log::Warn(L"ConfigStore: 迁移备份已存在，改用新备份路径 " + bak);
    }
    // 备份失败 = 不迁移（宁可不升级，也不能在没有退路的情况下改用户配置）
    if (!CopyFileW(path.c_str(), bak.c_str(), TRUE)) {
      const std::wstring e = mf::LastErrorText();
      if (err) *err = L"v1 迁移备份失败: " + e;
      mf::Log::Error(L"ConfigStore: v1 迁移备份失败，拒绝迁移: " + e);
      return false;
    }
    migrationBackupPath_ = bak;
    migratedFromV1_ = true;
    mf::Log::Info(L"ConfigStore: 检测到 schema=" + std::to_wstring(schema) + L"，开始 1→2 迁移（备份 " + bak + L"）");
  }

  // 内存里的 schema 恒为**本程序支持的版本**（3）：`Load` 的产物是"已升级后的配置"。
  //   ⚠ 这里曾经写死 `app.schema = 2`，导致读一个已经是 3 的文件时 cfg.schema 反而回到 2
  //     （A5 崩溃门禁当场抓到：`s.cfg.schema == 2` 与"无配置文件→默认"两条路径不一致）。
  AppConfig app;

  if (foldersV && foldersV->IsArray()) {
    const auto& arr = foldersV->AsArray();
    for (size_t i = 0; i < arr.size(); ++i) {
      FolderConfig f;
      if (!ParseFolder(arr[i], &f, v1)) {
        mf::Log::Warn(L"ConfigStore: folders[" + std::to_wstring(i) + L"] 不是对象，已跳过");
        continue;
      }
      app.folders.push_back(std::move(f));
    }
  } else if (singleV && singleV->IsObject()) {
    // B5 落盘形态（`"folder": {...}`）：升级到 B6 后**必须**还能读，
    //   否则用户的位置与条目会在第一次启动新版本时整体丢失。
    FolderConfig f;
    if (ParseFolder(*singleV, &f, v1)) {
      app.folders.push_back(std::move(f));
      mf::Log::Warn(L"ConfigStore: 读到旧版单文件夹形态 \"folder\" → 已提升为 folders[0]");
    }
  } else {
    mf::Log::Warn(L"ConfigStore: 缺 folders/folder（对抗输入）→ 用默认文件夹");
  }

  // settings：v1 迁移时 theme 取第一个文件夹的 appearance.theme（其余丢弃并记日志）
  const mf::json::Value* sv = root.Find("settings");
  app.settings = ParseSettings(sv);
  if (v1) {
    size_t dropped = 0;
    const std::wstring t = FirstV1Theme(root, &dropped);
    if (!t.empty()) {
      if (t == L"dark" || t == L"light" || t == L"auto") {
        app.settings.theme = t;
        mf::Log::Info(L"ConfigStore: v1 迁移 —— settings.theme = \"" + t + L"\"");
      } else {
        mf::Log::Warn(L"ConfigStore: v1 迁移 —— appearance.theme 非法值 \"" + t + L"\" → 回落 auto");
      }
    }
    if (dropped > 0) {
      mf::Log::Info(L"ConfigStore: v1 迁移 —— 丢弃 " + std::to_wstring(dropped) +
                    L" 个非首个文件夹的 appearance.theme（D7：主题只认全局）");
    }
  }

  NormalizeAppConfig(&app);

  // ---- D73 / B7b-1（2026-10-24）：schema 2 → 3，只做一件事 ----
  //   把老配置里那个 `theme:"auto"` 归正成 `dark`。
  //   为什么可以这么做：`theme` 直到 D73 才第一次被消费，schema 2 时代写进去的 `auto`
  //   是**出厂默认值**而不是用户的选择（面板上那行还标着"写而不读"）。
  //   为什么必须升版本号：不升的话，用户今天在面板里主动选了 auto，下次载入又会把它改回 dark。
  //   **只动 auto**：显式选过 dark/light 的用户一律保留。
  if (schema < 3) {
    if (app.settings.theme == L"auto") {
      app.settings.theme = L"dark";
      mf::Log::Info(L"ConfigStore: schema 2→3 迁移 —— settings.theme \"auto\" → \"dark\""
                    L"（旧值从未生效过；要跟系统请在面板里重新选「跟随系统」）");
    }
    app.schema = 3;
    migratedFromV2_ = true;
  }

  cfg = std::move(app);
  migratedFromV1_ = v1 && (schema < 2);

  mf::Log::Info(std::wstring(L"ConfigStore: 已载入 ") + std::to_wstring(cfg.folders.size()) +
                L" 个文件夹；schema=" + std::to_wstring(cfg.schema) +
                L"；settings.theme=" + cfg.settings.theme + L"，hotkey=" + cfg.settings.hotkey +
                L"，autostart=" + (cfg.settings.autostart ? L"true" : L"false"));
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
  if (sz.QuadPart > static_cast<LONGLONG>(kMaxConfigBytes)) {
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

// ---- 配置 → JSON 文本（Save / SaveAtomic 的**唯一实现**）----
namespace {
std::string ConfigToJsonText(const AppConfig& cfg) {
  mf::json::Array folders;
  folders.reserve(cfg.folders.size());
  for (const auto& f : cfg.folders) {
    mf::json::Object positions;
    for (const auto& [mon, p] : f.positions) positions[mf::json::ToUtf8(mon)] = PosToJson(p);

    mf::json::Object appearance;
    if (!f.grid.empty()) appearance["grid"] = mf::json::Value(mf::json::ToUtf8(f.grid));
    const std::wstring normMode = NormalizeWindowMode(f.windowMode, true);
    if (!normMode.empty()) appearance["windowMode"] = mf::json::Value(mf::json::ToUtf8(normMode));

    mf::json::Object source;
    source["mode"] = mf::json::Value(mf::json::ToUtf8(f.sourceMode));
    source["path"] = mf::json::Value(mf::json::ToUtf8(f.sourcePath));

    mf::json::Object fo;
    fo["id"] = mf::json::Value(mf::json::ToUtf8(f.id));
    fo["name"] = mf::json::Value(mf::json::ToUtf8(f.name));
    fo["label"] = mf::json::Value(mf::json::ToUtf8(f.label));
    fo["lastMonitor"] = mf::json::Value(mf::json::ToUtf8(f.lastMonitor));
    fo["positions"] = mf::json::Value(std::move(positions));
    fo["appearance"] = mf::json::Value(std::move(appearance));
    fo["source"] = mf::json::Value(std::move(source));

    // items[] —— **只在 hasItems 时写出**（"未配置 ≠ 空配置"，见头文件取舍 2）
    if (f.hasItems) {
      mf::json::Array arr;
      arr.reserve(f.items.size());
      for (const auto& it : f.items) {
        mf::json::Object e;
        e["path"] = mf::json::Value(mf::json::ToUtf8(it.path));
        e["order"] = mf::json::Value(it.order);
        e["display"] = mf::json::Value(mf::json::ToUtf8(it.display));
        e["icon"] = mf::json::Value(mf::json::ToUtf8(it.icon));
        arr.push_back(mf::json::Value(std::move(e)));
      }
      fo["items"] = mf::json::Value(std::move(arr));
    }
    folders.push_back(mf::json::Value(std::move(fo)));
  }

  mf::json::Object root;
  root["schema"] = mf::json::Value(3);
  root["settings"] = SettingsToJson(cfg.settings);
  root["folders"] = mf::json::Value(std::move(folders));
  return mf::json::Value(std::move(root)).Dump(true);
}
}  // namespace

bool ConfigStore::Save(std::wstring* err) const {
  const std::string text = ConfigToJsonText(cfg);
  const std::wstring target = path.empty() ? (DefaultRoot() + L"\\folders.json") : path;
  return WriteFileAtomic(target, text, err);
}

bool ConfigStore::WriteFileAtomic(const std::wstring& target, const std::string& utf8,
                                  std::wstring* err) const {
  // 附录 C.2 红线⑤：真正的原子写 —— 同目录临时文件 → 写全 + FlushFileBuffers → 原子替换。
  //   B6 起替换用 **ReplaceFileW**（它同时把旧版本留成 `folders.json.bak`，设计-v6 §7.1）；
  //   目标不存在时回落 MoveFileEx（此时没有"旧版本"可备份）。
  if (target.empty()) {
    if (err) *err = L"目标路径为空（Save 前需先 Load 以确定路径）";
    return false;
  }
  if (utf8.size() > kMaxConfigBytes) {
    if (err) {
      *err = L"配置大小超过上限（" + std::to_wstring(utf8.size()) + L" > " +
             std::to_wstring(kMaxConfigBytes) + L" 字节），已拒绝保存以防下次无法载入";
    }
    return false;
  }

  std::wstring dir = target;
  size_t slash = dir.find_last_of(L"\\/");
  dir = (slash == std::wstring::npos) ? L"." : dir.substr(0, slash);
  // 夹具会指向独立目录：目录不存在时先建（否则 CreateFile 直接失败，报错指向不明）
  SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);

  const std::wstring tmp = target + L".tmp." + std::to_wstring(GetCurrentProcessId());
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (err) *err = L"临时文件创建失败: " + mf::LastErrorText();
    return false;
  }
  DWORD written = 0;
  BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
  // X-07：Flush / Close 的返回值也必须检查 —— 刷盘失败（磁盘满、I/O 错误、卷失效）时
  //   数据可能只在系统缓存里，此时继续替换正式配置会破坏"写全并落盘后才替换"的原子写承诺。
  BOOL flushed = FlushFileBuffers(h);
  DWORD flushError = flushed ? ERROR_SUCCESS : GetLastError();
  BOOL closed = CloseHandle(h);
  DWORD closeError = closed ? ERROR_SUCCESS : GetLastError();
#ifdef MF_WITH_PROBES
  // 真句柄始终关闭，只替换返回结果。
  if (saveFault == SaveFault::Flush) { flushed = FALSE; flushError = ERROR_WRITE_FAULT; }
  if (saveFault == SaveFault::Close) { closed = FALSE; closeError = ERROR_INVALID_HANDLE; }
#endif
  if (!ok || written != utf8.size()) {
    if (err) *err = L"临时文件写入失败";
    DeleteFileW(tmp.c_str());
    return false;
  }
  if (!flushed || !closed) {
    SetLastError(!flushed ? flushError : closeError);
    const auto detail = mf::LastErrorText();
    const auto message = std::wstring(!flushed ? L"临时文件刷盘失败: " : L"临时文件关闭失败: ") + detail;
    if (err) *err = message;
    mf::Log::Warn(L"ConfigStore: 未替换正式配置，" + message);
    DeleteFileW(tmp.c_str());   // 不留下垃圾临时文件，也不碰正式配置
    return false;
  }

  const std::wstring bak = target + L".bak";
  if (mf::FileExists(target)) {
    if (ReplaceFileW(target.c_str(), tmp.c_str(), bak.c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS,
                     nullptr, nullptr)) {
      return true;
    }
    // ReplaceFileW 失败（例如 .bak 被占用）：退到 MoveFileEx —— **丢备份但不丢数据**。
    //   这里必须记录：静默退化会让"应有 .bak"的验收变成假绿。
    mf::Log::Warn(std::wstring(L"ConfigStore: ReplaceFileW 失败（本次无 .bak）: ") + mf::LastErrorText());
  }
  if (!MoveFileExW(tmp.c_str(), target.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::wstring e = mf::LastErrorText();
    DeleteFileW(tmp.c_str());   // 不留下垃圾临时文件
    if (err) *err = L"MoveFileEx 替换失败: " + e;
    return false;
  }
  return true;
}

bool ConfigStore::SaveAtomic(std::wstring* err) const { return Save(err); }

}  // namespace mf
