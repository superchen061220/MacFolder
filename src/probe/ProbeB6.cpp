// MacFolder · probe/ProbeB6.cpp
// B6（2026-10-21）验收探针：`--test-config` / `--test-app` / `--test-crash`（+ A5 子进程 `--save-loop`）
//
// 为什么单独一支：
//   B6 验的是**配置契约与进程级行为**（schema 迁移 / settings 校验 / 多文件夹 / 原子写 / 热键 / 自启 /
//   菜单冻结清单），与渲染/动画/拖放都无关。塞进 ProbeWidget 会让每条断言都得先跑一分钟动画；
//   塞进 ProbeB5 会让"落盘"与"条目操作"两种失败混在一张表里。
//
// 逐条对齐批次计划 B6 卡与 §E 验收表：
//   A5  强杀 16 次后零丢失           → Crash 段（真实子进程 + TerminateProcess）
//   A13 热键注册/冲突/改键提示        → App 段（RegisterHotKey 真实注册 + 同键二次注册必失败）
//   KI-032 schema 1→2 迁移           → Config 段（v1 样例 + 三类对抗输入 + 备份/写回）
//   KI-038 settings 全字段           → Config 段（默认值 / 往返 / 非法值回落 + 原值入日志）
//   KI-039 菜单清单冻结              → App 段（托盘 6 项 / 面板 7 项的项数与项序）
//   D4   自启默认关                  → App 段（独立值名往返，不动真实自启项）
//
// 全部**程序内驱动**：不注入键鼠、不投递合成输入、不动他人窗口（附录 C）。
// 退出码：0 = 全过；2 = 有 FAIL。`--*-break` 为门禁 0 的故意破坏（证明夹具真的会红）。

#include <windows.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "app/Autostart.h"
#include "app/SingleInstance.h"
#include "app/TrayHost.h"
#include <limits>
#include "common/CmdLine.h"
#include "common/Dpi.h"
#include "common/Json.h"
#include "common/Hotkey.h"
#include "common/Log.h"
#include "shell/IconService.h"
#include "common/Util.h"
#include "config/ConfigStore.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"
#include "ui/FolderWindow.h"
#include "ui/LayoutEngine.h"
#include "ui/Material.h"

namespace mf {
namespace {

probe::Gate g_gate(L"b6");
std::wstring& g_table = g_gate.table;
int& g_checks = g_gate.checks;
int& g_bad = g_gate.bad;

void Row(const std::wstring& s) { g_gate.Row(s); }

void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
  g_gate.Check(name, cond, detail);
}

bool WriteReport(const std::wstring& dir, const std::wstring& file, const std::wstring& text) {
  return g_gate.Write(dir, file, text);
}

std::wstring MakeSandbox(const wchar_t* tag) {
  wchar_t tmp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, tmp);
  wchar_t buf[MAX_PATH]{};
  _snwprintf_s(buf, _TRUNCATE, L"%smf-b6-%s-%lu-%lld", tmp, tag, GetCurrentProcessId(),
               (long long)GetTickCount64());
  CreateDirectoryW(buf, nullptr);
  return buf;
}

std::string Utf8(const std::wstring& w) { return mf::Narrow(w); }

bool WriteTextFile(const std::wstring& path, const std::string& utf8) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD w = 0;
  const BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &w, nullptr);
  CloseHandle(h);
  return ok && w == utf8.size();
}

bool ReadAllBytes(const std::wstring& path, std::string* out) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER sz{};
  GetFileSizeEx(h, &sz);
  std::string bytes((size_t)sz.QuadPart, '\0');
  DWORD rd = 0;
  const BOOL ok = ReadFile(h, bytes.data(), (DWORD)bytes.size(), &rd, nullptr);
  CloseHandle(h);
  if (!ok || rd != bytes.size()) return false;
  *out = std::move(bytes);
  return true;
}

// 日志里是否出现过某个 token（纪律 3 的"原值已记录"要可判定，不能只断言内存回落）
bool LogContains(const std::wstring& token) {
  const std::wstring path = Log::CurrentPath();
  if (path.empty()) return false;
  std::string bytes;
  if (!ReadAllBytes(path, &bytes)) return false;
  const std::string needle = Utf8(token);
  return bytes.find(needle) != std::string::npos;
}

// A5 夹具：子进程是否已经**写过至少一次**（文件里出现 crash-N 标记）。
//   为什么要轮询：只按固定时长等 ⇒ 有时子进程还在初始化就被杀，测了个"没在写的进程"。
bool FileHasCrashMarker(const std::wstring& path) {
  std::string bytes;
  if (!ReadAllBytes(path, &bytes)) return false;
  return bytes.find("crash-") != std::string::npos;
}

bool HasTmpLeftover(const std::wstring& dir) {
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((dir + L"\\folders.json.tmp.*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return false;
  FindClose(h);
  return true;
}

std::wstring SettingsDump(const Settings& s) {
  wchar_t buf[512]{};
  _snwprintf_s(buf, _TRUNCATE,
               L"theme=%s glass=%.3f grid=%s mode=%s collapse=%d hotkey=%s coexist=%d "
               L"portable=%d onboard=%d autostart=%d",
               s.theme.c_str(), s.glassStrength, s.grid.c_str(), s.windowMode.c_str(),
               (int)s.collapseAfterLaunch, s.hotkey.c_str(), (int)s.coexistWarn, (int)s.portable,
               (int)s.onboardingDone, (int)s.autostart);
  return buf;
}

bool SettingsEqual(const Settings& a, const Settings& b) {
  return a.theme == b.theme && a.glassStrength == b.glassStrength && a.grid == b.grid &&
         a.windowMode == b.windowMode && a.collapseAfterLaunch == b.collapseAfterLaunch &&
         a.hotkey == b.hotkey && a.coexistWarn == b.coexistWarn && a.portable == b.portable &&
         a.onboardingDone == b.onboardingDone && a.autostart == b.autostart;
}

}  // namespace

// ===========================================================================
// --test-config
// ===========================================================================
int RunTestConfig(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"config-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-config 开始，输出目录: " + dir + (injectBreak ? L"（破坏模式）" : L""));
  g_table += L"# B6 test-config 判定表（KI-032 迁移 / KI-038 settings 全字段 / 原子写）\n";
  if (injectBreak) g_table += L"> 破坏模式：故意改错期望值，用于证明这套判定表会红\n";

  Check(L"JSON 非有限数写为 null",
        json::Value(std::numeric_limits<double>::quiet_NaN()).Dump() == "null" &&
        json::Value(std::numeric_limits<double>::infinity()).Dump() == "null");
  json::Value number;
  Check(L"JSON 拒绝前导零和缺少数字的小数、指数",
        !json::Parse("01", &number) && !json::Parse("-01", &number) &&
        !json::Parse("1.", &number) && !json::Parse("1e", &number) &&
        !json::Parse("1e+", &number) && !json::Parse("1e9999", &number) &&
        json::Parse("-0.25E+2", &number) && !json::Parse("0", nullptr));
  {
    const double samples[] = {
        std::numeric_limits<double>::max(),
        std::numeric_limits<double>::lowest(),
        1e300,
        0.1234567890123456,
    };
    bool roundTripOk = true;
    for (double v : samples) {
      json::Value parsed;
      const std::string dumped = json::Value(v).Dump();
      if (!json::Parse(dumped, &parsed) || !parsed.IsNumber() || parsed.AsNumber() != v) {
        roundTripOk = false;
        break;
      }
    }
    Check(L"JSON 有限浮点极值与高精度小数往返回读", roundTripOk);
  }

  const std::wstring sandbox = MakeSandbox(L"config");
  const std::wstring cfgPath = sandbox + L"\\folders.json";

  {
    ConfigStore custom;
    custom.path = sandbox + L"\\custom.json";
    const auto stale = custom.path + L".tmp.98765";
    const auto unrelated = custom.path + L".tmp.notes";
    std::wstring err;
    const bool ready = WriteTextFile(custom.path + L".bak", R"({"schema":2,"folders":[]})") &&
                       WriteTextFile(stale, "partial") && WriteTextFile(unrelated, "keep");
    Check(L"自定义配置恢复备份并仅清理数字后缀临时文件",
          ready && custom.Load(&err) && GetFileAttributesW(custom.path.c_str()) != INVALID_FILE_ATTRIBUTES &&
          GetFileAttributesW(stale.c_str()) == INVALID_FILE_ATTRIBUTES &&
          GetFileAttributesW(unrelated.c_str()) != INVALID_FILE_ATTRIBUTES);
  }

  for (auto fault : {ConfigStore::SaveFault::Flush, ConfigStore::SaveFault::Close}) {
    ConfigStore test;
    test.path = sandbox + L"\\fault.json";
    test.saveFault = fault;
    const auto tmp = test.path + L".tmp." + std::to_wstring(GetCurrentProcessId());
    std::wstring error;
    std::string original, backup;
    const std::wstring stage = fault == ConfigStore::SaveFault::Flush ? L"刷盘" : L"关闭";
    Check(L"X-07 " + stage + L"失败保留主文件与备份，清理临时文件",
          WriteTextFile(test.path, "old") && WriteTextFile(test.path + L".bak", "backup") &&
          !test.SaveAtomic(&error) && error.find(stage) != std::wstring::npos &&
          ReadAllBytes(test.path, &original) && original == "old" &&
          ReadAllBytes(test.path + L".bak", &backup) && backup == "backup" &&
          GetFileAttributesW(tmp.c_str()) == INVALID_FILE_ATTRIBUTES);
  }

  // B13-02：序列化结果超过 1 MiB 上限时拒绝写入，保留原配置字节且不留临时文件
  {
    ConfigStore over;
    over.path = sandbox + L"\\oversize.json";
    over.EnsurePrimaryFolder().name = L"基线";
    std::wstring error;
    std::string beforeBytes, afterBytes;
    const bool savedBase = over.SaveAtomic(&error) && ReadAllBytes(over.path, &beforeBytes);
    auto& f = over.EnsurePrimaryFolder();
    f.hasItems = true;
    const std::wstring pad(600, L'A');
    for (int i = 0; i < 1800; ++i) {
      ConfigItem it;
      it.path = L"C:\\oversize\\" + std::to_wstring(i) + L".exe";
      it.order = i;
      it.display = pad;
      f.items.push_back(std::move(it));
    }
    error.clear();
    const bool blocked = !over.SaveAtomic(&error);
    const auto tmp = over.path + L".tmp." + std::to_wstring(GetCurrentProcessId());
    ConfigStore reload;
    reload.path = over.path;
    std::wstring loadErr;
    Check(L"B13-02 超 1 MiB 配置拒绝覆盖原文件且原文件仍可载入",
          savedBase && blocked && !error.empty() &&
          ReadAllBytes(over.path, &afterBytes) && afterBytes == beforeBytes &&
          GetFileAttributesW(tmp.c_str()) == INVALID_FILE_ATTRIBUTES &&
          reload.Load(&loadErr) && reload.cfg.folders.size() == 1 &&
          reload.cfg.folders[0].name == L"基线",
          error);
  }

  // ---- S1：settings 缺省值（配置里没有 settings 字段）----
  {
    const std::string json = R"({"schema":2,"folders":[
      {"id":"g-01","name":"A","positions":{"\\\\.\\DISPLAY1":{"x":10,"y":20}},
       "items":[{"path":"C:\\a.lnk","order":0,"display":"","icon":""}]}]})";
    Check(L"S1 夹具写盘", WriteTextFile(cfgPath, json));
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S1 Load 成功", ok, err);
    Settings d;   // 默认值（设计-v6 §7.1.1）
    if (injectBreak) d.theme = L"__break__";   // 门禁 0：故意把默认主题写错（D73 后默认是 dark）
    Check(L"S1 settings 全字段缺省值", SettingsEqual(s.cfg.settings, d), SettingsDump(s.cfg.settings));
    Check(L"S1 folders 数量", s.cfg.folders.size() == 1,
          L"n=" + std::to_wstring(s.cfg.folders.size()));
  }

  // ---- S2：全字段往返（非默认值）+ 多文件夹不串味 ----
  {
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    if (!s.Load(&err)) Check(L"S2 前置载入", false, err);
    s.cfg.settings.theme = L"dark";
    s.cfg.settings.glassStrength = 0.25;
    s.cfg.settings.grid = L"5x4";
    s.cfg.settings.windowMode = L"fixed";
    s.cfg.settings.collapseAfterLaunch = true;
    s.cfg.settings.hotkey = L"Ctrl+Shift+F5";
    s.cfg.settings.coexistWarn = false;
    s.cfg.settings.portable = true;
    s.cfg.settings.onboardingDone = true;
    s.cfg.settings.autostart = false;
    s.cfg.folders[0].grid = L"6x3";
    s.cfg.folders[0].windowMode = L"zoom";
    s.cfg.folders[0].positions.clear();
    s.cfg.folders[0].positions.emplace_back(L"\\\\.\\DISPLAY1", Position{10, 20});
    s.cfg.folders[0].positions.emplace_back(L"\\\\.\\DISPLAY2", Position{300, 40});

    FolderConfig f2;
    f2.id = L"g-02";
    f2.name = L"第二个";
    f2.positions.emplace_back(L"\\\\.\\DISPLAY1", Position{500, 600});
    ConfigItem it;
    it.path = L"C:\\b.lnk";
    it.order = 0;
    f2.items.push_back(it);
    f2.hasItems = true;
    s.cfg.folders.push_back(f2);

    Check(L"S2 原子写成功", s.SaveAtomic(&err), err);

    ConfigStore r;
    r.path = cfgPath;
    Check(L"S2 重新载入成功", r.Load(&err), err);
    Check(L"S2 settings 全字段往返", SettingsEqual(r.cfg.settings, s.cfg.settings),
          SettingsDump(r.cfg.settings));
    Check(L"S2 多文件夹数量", r.cfg.folders.size() == 2,
          L"n=" + std::to_wstring(r.cfg.folders.size()));
    bool posOk = r.cfg.folders.size() == 2 && r.cfg.folders[0].positions.size() == 2 &&
                 r.cfg.folders[1].positions.size() == 1;
    Check(L"S2 每文件夹 positions 不串", posOk);
    Check(L"S2 items 跟随各自的文件夹",
          r.cfg.folders.size() == 2 && r.cfg.folders[1].hasItems &&
              r.cfg.folders[1].items.size() == 1 && r.cfg.folders[1].items[0].path == L"C:\\b.lnk");
    Check(L"S2 单文件夹自定义 grid 覆写往返（6x3）",
          r.cfg.folders.size() == 2 && r.cfg.folders[0].grid == L"6x3" &&
              r.cfg.folders[1].grid.empty());
    Check(L"S2 单文件夹 windowMode 覆写往返（zoom 覆盖全局 fixed）",
          r.cfg.folders.size() == 2 && r.cfg.folders[0].windowMode == L"zoom" &&
              EffectiveWindowMode(r.cfg.settings, r.cfg.folders[0]) == L"zoom" &&
              !IsFixedWindowMode(r.cfg.settings, r.cfg.folders[0]));
    Check(L"S2 单文件夹 windowMode 空串继承全局 fixed",
          r.cfg.folders.size() == 2 && r.cfg.folders[1].windowMode.empty() &&
              EffectiveWindowMode(r.cfg.settings, r.cfg.folders[1]) == L"fixed" &&
              IsFixedWindowMode(r.cfg.settings, r.cfg.folders[1]));
    Check(L"S2 写出的文件是 schema 3 + settings + folders", [&] {
      std::string bytes;
      if (!ReadAllBytes(cfgPath, &bytes)) return false;
      return bytes.find("\"schema\": 3") != std::string::npos &&
             bytes.find("\"settings\"") != std::string::npos &&
             bytes.find("\"folders\"") != std::string::npos &&
             // D60：写侧不再输出已被删除的 expand
             bytes.find("\"expand\"") == std::string::npos;
    }());
  }

  // ---- S3：非法值回落 + **原值入日志**（纪律 3）----
  {
    const std::wstring token = L"B6ILLEGAL" + std::to_wstring(GetCurrentProcessId());
    const std::string json =
        "{\"schema\":2,\"settings\":{\"theme\":\"" + Utf8(token) +
        "\",\"glassStrength\":5,\"expand\":\"up\",\"grid\":\"9x9\",\"windowMode\":\"floating\","
        "\"hotkey\":\"Space\",\"collapseAfterLaunch\":\"yes\",\"coexistWarn\":0},"
        "\"folders\":[{\"id\":\"g-01\",\"name\":\"A\",\"appearance\":{\"grid\":\"9x2\",\"windowMode\":\"bogus\"}}]}";
    Check(L"S3 夹具写盘", WriteTextFile(cfgPath, json));
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S3 非法值不导致载入失败", ok, err);
    Settings d;
    Check(L"S3 非法 theme 回落默认（D73 起 = dark）", s.cfg.settings.theme == d.theme, s.cfg.settings.theme);
    Check(L"S3 glassStrength 越界回落 0.5", s.cfg.settings.glassStrength == 0.5);
    Check(L"D60 旧配置里的 settings.expand 被忽略（并记日志）", LogContains(L"settings.expand 已按 D60 删除"));
    Check(L"S3 非法 grid 回落 3x3", s.cfg.settings.grid == L"3x3");
    Check(L"S3 非法 appearance.grid 回落空串跟随全局",
          !s.cfg.folders.empty() && s.cfg.folders[0].grid.empty());
    Check(L"S3 非法 settings.windowMode 回落 zoom", s.cfg.settings.windowMode == L"zoom",
          s.cfg.settings.windowMode);
    Check(L"S3 非法 appearance.windowMode 回落空串跟随全局",
          !s.cfg.folders.empty() && s.cfg.folders[0].windowMode.empty() &&
              EffectiveWindowMode(s.cfg.settings, s.cfg.folders[0]) == L"zoom");
    Check(L"S3 非法 hotkey 回落默认", s.cfg.settings.hotkey == kDefaultHotkey, s.cfg.settings.hotkey);
    Check(L"S3 类型错误 collapseAfterLaunch 回落 false", !s.cfg.settings.collapseAfterLaunch);
    Check(L"S3 类型错误 coexistWarn 回落 true", s.cfg.settings.coexistWarn);
    Check(L"S3 原值进了日志（不是静默丢弃）", LogContains(token), token);
  }

  // ---- S3b（2026-10-25）：超大 JSON number 不得触发 UB ----
  {
    const std::wstring p = sandbox + L"\\huge-schema.json";
    Check(L"S3b 夹具写 schema=1e300", WriteTextFile(p, R"({"schema":1e300,"folders":[]})"));
    ConfigStore s;
    s.path = p;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S3b 超大 schema 不崩溃且拒绝（高于 3）", !ok, err);
    Check(L"S3b 拒绝时文件未被改写",
          [&] {
            std::string a, b;
            return ReadAllBytes(p, &a) && a == std::string(R"({"schema":1e300,"folders":[]})");
          }());
  }
  {
    const std::wstring p = sandbox + L"\\huge-order.json";
    Check(L"S3b 夹具写 order=1e300", WriteTextFile(
        p, R"({"schema":2,"folders":[{"id":"g-01","name":"x","items":[{"path":"C:\\a.lnk","order":1e300},{"path":"C:\\b.lnk","order":2}]}]})"));
    ConfigStore s;
    s.path = p;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S3b 超大 order 不崩溃、载入成功", ok, err);
    Check(L"S3b 超大 order 被收敛到正常顺序", s.cfg.folders.size() == 1 &&
                                                   s.cfg.folders[0].items.size() == 2 &&
                                                   s.cfg.folders[0].items[1].path == L"C:\\a.lnk");
  }

  // ---- S4：schema 1→2 迁移（KI-032）----
  {
    const std::wstring v1Path = sandbox + L"\\v1.json";
    const std::string v1 = R"({"schema":1,"folder":{
      "id":"g-01","name":"旧文件夹","label":"旧",
      "monitor":"\\\\.\\DISPLAY1","x":120,"y":640,
      "appearance":{"theme":"dark","grid":"4x4","expand":"right"},
      "items":[{"path":"C:\\a.lnk","order":0,"display":"","icon":""}]}})";
    Check(L"S4 夹具写 v1 配置", WriteTextFile(v1Path, v1));

    ConfigStore s;
    s.path = v1Path;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S4 v1 载入成功", ok, err);
    Check(L"S4 标记为已迁移", s.migratedFromV1());
    Check(L"S4 迁移后 schema=3（1→2→3 一次走到位）", s.cfg.schema == 3);
    const bool posOk = s.cfg.folders.size() == 1 && s.cfg.folders[0].positions.size() == 1 &&
                       s.cfg.folders[0].positions[0].first == L"\\\\.\\DISPLAY1" &&
                       s.cfg.folders[0].positions[0].second.x == 120 &&
                       s.cfg.folders[0].positions[0].second.y == 640;
    Check(L"S4 monitor/x/y → positions 映射", posOk);
    Check(L"S4 lastMonitor 取旧 monitor", s.cfg.folders.size() == 1 &&
                                               s.cfg.folders[0].lastMonitor == L"\\\\.\\DISPLAY1");
    Check(L"S4 首个文件夹的 appearance.theme → settings.theme",
          s.cfg.settings.theme == L"dark", s.cfg.settings.theme);
    Check(L"S4 appearance.grid 保留为每文件夹覆盖",
          s.cfg.folders.size() == 1 && s.cfg.folders[0].grid == L"4x4");
    Check(L"D60 迁移时 appearance.expand 被忽略（记日志）",
          LogContains(L"appearance.expand 已按 D60 删除"));
    Check(L"S4 items 不丢", s.cfg.folders.size() == 1 && s.cfg.folders[0].hasItems &&
                                 s.cfg.folders[0].items.size() == 1);

    // 先备份再写：备份存在且**逐字节等于**迁移前的文件
    std::string before, backup;
    const std::wstring bakPath = v1Path + L".bak-v1";
    const bool bakOk = ReadAllBytes(v1Path, &before) && ReadAllBytes(bakPath, &backup) &&
                       before == backup;
    Check(L"S4 迁移前备份 .bak-v1 且逐字节一致", bakOk, bakPath);

    // 写回：Save 之后磁盘上必须是 schema 2，且不再有 v1 的 monitor 字段
    Check(L"S4 迁移后写回", s.SaveAtomic(&err), err);
    std::string after;
    Check(L"S4 写回后可读", ReadAllBytes(v1Path, &after));
    Check(L"S4 磁盘上已是 schema 3 + folders[]（且 monitor/expand 已消失）",
          after.find("\"schema\": 3") != std::string::npos &&
              after.find("\"folders\"") != std::string::npos &&
              after.find("\"monitor\"") == std::string::npos &&
              after.find("\"expand\"") == std::string::npos);
  }

  // ---- S4c（2026-10-25）：已有 .bak-v1 时迁移必须继续，且不覆盖旧备份 ----
  {
    const std::wstring p = sandbox + L"\\v1-existing-bak.json";
    const std::string v1 = R"({"schema":1,"folder":{"id":"g-01","name":"旧","monitor":"M","x":1,"y":2}})";
    Check(L"S4c 夹具写 v1 + 既有备份",
          WriteTextFile(p, v1) && WriteTextFile(p + L".bak-v1", "OLD-BACKUP"));
    ConfigStore s;
    s.path = p;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S4c 既有备份不阻止迁移", ok, err);
    std::string bak;
    Check(L"S4c 旧备份未被覆盖",
          ReadAllBytes(p + L".bak-v1", &bak) && bak == "OLD-BACKUP");
  }

  // ---- S4b（B7b-1 / D73）：schema 2 → 3 **只做 theme 归正** ----
  //   为什么要这条：`settings.theme` 直到 D73 才第一次被消费，schema 2 时代写进盘的 `auto`
  //   是**出厂默认值**而不是用户选择 ⇒ 一次性归正成 `dark`（用户 2026-10-24 选 A）。
  //   但迁移**只许动 auto**，且**只许动一次** —— 用户在面板里主动选「跟随系统」后必须保住，
  //   否则每次启动都被改回去。三条断言正好守住这三件事。
  {
    // (a) schema 2 + auto ⇒ 归正为 dark
    const std::wstring p = sandbox + L"\\v2-auto.json";
    Check(L"S4b 夹具写 schema 2 + auto",
          WriteTextFile(p, "{\"schema\":2,\"settings\":{\"theme\":\"auto\"},\"folders\":[]}"));
    ConfigStore s;
    s.path = p;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S4b schema 2 载入成功", ok, err);
    Check(L"S4b 标记 2→3 已迁移", s.migratedFromV2());
    Check(L"S4b auto → dark", s.cfg.settings.theme == L"dark", s.cfg.settings.theme);
    Check(L"S4b schema 升到 3", s.cfg.schema == 3, std::to_wstring(s.cfg.schema));
    Check(L"S4b 归正进了日志", LogContains(L"schema 2→3 迁移"));

    // (b) schema 2 + 用户显式选的 light ⇒ **不许**动
    const std::wstring p2 = sandbox + L"\\v2-light.json";
    Check(L"S4b 夹具写 schema 2 + light",
          WriteTextFile(p2, "{\"schema\":2,\"settings\":{\"theme\":\"light\"},\"folders\":[]}"));
    ConfigStore s2;
    s2.path = p2;
    const bool ok2 = s2.Load(&err);
    Check(L"S4b schema 2 + light 载入成功", ok2, err);
    Check(L"S4b 显式 light 不被迁移改动", s2.cfg.settings.theme == L"light",
          s2.cfg.settings.theme);

    // (c) 负向：schema 3 + auto（迁移之后用户自己选的）⇒ 必须保留 auto，且不再标记迁移
    const std::wstring p3 = sandbox + L"\\v3-auto.json";
    Check(L"S4b 夹具写 schema 3 + auto",
          WriteTextFile(p3, "{\"schema\":3,\"settings\":{\"theme\":\"auto\"},\"folders\":[]}"));
    ConfigStore s3;
    s3.path = p3;
    const bool ok3 = s3.Load(&err);
    Check(L"S4b schema 3 + auto 载入成功", ok3, err);
    Check(L"S4b 已迁移过的 auto 必须保留（不许每次启动都改回 dark）",
          s3.cfg.settings.theme == L"auto" && !s3.migratedFromV2(), s3.cfg.settings.theme);
  }

  // ---- S5：三类对抗输入（坏 schema / 缺字段 / 空 folders）----
  {
    // (a) 坏 schema：高版本 —— 拒绝载入且**不覆盖**
    const std::wstring p = sandbox + L"\\bad-schema.json";
    WriteTextFile(p, R"({"schema":99,"folders":[]})");
    ConfigStore s;
    s.path = p;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S5a 高 schema 拒绝载入", !ok, err);
    std::string bytes;
    ReadAllBytes(p, &bytes);
    Check(L"S5a 拒绝时不动原文件", bytes.find("\"schema\":99") != std::string::npos);

    // (b) 缺字段：只有 schema —— 用默认值 + 默认文件夹，不崩
    const std::wstring p2 = sandbox + L"\\missing.json";
    WriteTextFile(p2, R"({"schema":2})");
    ConfigStore s2;
    s2.path = p2;
    const bool ok2 = s2.Load(&err);
    Check(L"S5b 缺字段仍可载入", ok2, err);
    Check(L"S5b 补出默认文件夹", s2.cfg.folders.size() == 1 && s2.cfg.folders[0].id == L"g-01");
    Check(L"S5b settings 用默认值", SettingsEqual(s2.cfg.settings, Settings{}));

    // (c) 空 folders：补默认文件夹，但**保留**已写的 settings（不能顺手覆盖别处）
    const std::wstring p3 = sandbox + L"\\empty-folders.json";
    WriteTextFile(p3, R"({"schema":2,"settings":{"grid":"5x4"},"folders":[]})");
    ConfigStore s3;
    s3.path = p3;
    const bool ok3 = s3.Load(&err);
    Check(L"S5c 空 folders 仍可载入", ok3, err);
    Check(L"S5c 补出默认文件夹", s3.cfg.folders.size() == 1);
    Check(L"S5c 已写 settings 不被覆盖", s3.cfg.settings.grid == L"5x4", s3.cfg.settings.grid);
  }

  // ---- S6：原子写留下 .bak（上一版本）且不残留 .tmp ----
  {
    const std::wstring p = sandbox + L"\\bak.json";
    ConfigStore s;
    s.path = p;
    std::wstring err;
    s.Load(&err);
    s.cfg.settings.grid = L"3x3";
    s.SaveAtomic(&err);
    s.cfg.settings.grid = L"4x4";
    s.SaveAtomic(&err);

    const std::wstring bakPath = p + L".bak";
    std::string cur, bak;
    const bool ok = ReadAllBytes(p, &cur) && ReadAllBytes(bakPath, &bak);
    Check(L"S6 第二次写留下 .bak", ok, bakPath);
    Check(L"S6 .bak 是上一版本（grid 3x3）",
          bak.find("\"grid\": \"3x3\"") != std::string::npos);
    Check(L"S6 当前文件是新版本（grid 4x4）",
          cur.find("\"grid\": \"4x4\"") != std::string::npos);
    Check(L"S6 不残留 .tmp", !HasTmpLeftover(sandbox));
  }

  // A5：模拟 ReplaceFileW 已移走旧主文件、尚未发布新内容的中断点。
  {
    const auto recoveryDir = MakeSandbox(L"replace");
    const auto path = recoveryDir + L"\\folders.json";
    const auto backup = path + L".bak";
    const auto temp = path + L".tmp.1234";
    ConfigStore s;
    s.path = path;
    std::wstring err;
    const std::string old = R"({"schema":3,"settings":{"grid":"4x4"},"folders":[]})";
    const std::string current = R"({"schema":3,"settings":{"grid":"5x4"},"folders":[]})";
    std::string bytes;
    Check(L"S6b 只有备份时不恢复已删除的配置",
          WriteTextFile(backup, old) && s.Load(&err) && !mf::FileExists(path));
    const bool staged = WriteTextFile(temp, "{");
    HANDLE lock = CreateFileW(backup.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool rejected = !s.Load(&err);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    Check(L"S6b 备份被占用时拒绝回落默认，保留现场", staged && lock != INVALID_HANDLE_VALUE &&
          rejected && !err.empty() && mf::FileExists(backup) && mf::FileExists(temp));
    Check(L"S6b 替换中断时恢复上一版且不采用残缺临时文件",
          s.Load(&err) && s.cfg.settings.grid == L"4x4" &&
          ReadAllBytes(path, &bytes) && bytes == old && !HasTmpLeftover(recoveryDir));
    Check(L"S6b 已有主文件优先，保留备份", WriteTextFile(backup, old) &&
          WriteTextFile(path, current) && WriteTextFile(temp, "{") && s.Load(&err) &&
          ReadAllBytes(path, &bytes) && bytes == current && ReadAllBytes(backup, &bytes) &&
          bytes == old && !HasTmpLeftover(recoveryDir));
  }

  g_table += L"\n# 汇总: checks=" + std::to_wstring(g_checks) + L" fail=" +
             std::to_wstring(g_bad) + L"\n";
  WriteReport(dir, L"B6-test-config.md", g_table);
  Log::Info(L"test-config 结束: checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

// ===========================================================================
// --test-app：热键 / 自启 / 菜单冻结 / 文件夹命名 / 网格文本
// ===========================================================================
namespace {

void TestHotkey() {
  struct RowT {
    const wchar_t* text;
    bool ok;
    UINT mods;
    UINT vk;
  };
  const RowT rows[] = {
      {L"Ctrl+Alt+Space", true, MOD_CONTROL | MOD_ALT, VK_SPACE},
      {L"ctrl+shift+f5", true, MOD_CONTROL | MOD_SHIFT, VK_F5},
      {L"Win+Alt+K", true, MOD_WIN | MOD_ALT, L'K'},
      {L"Ctrl+Alt+9", true, MOD_CONTROL | MOD_ALT, L'9'},
      {L"Space", false, 0, 0},          // 裸键拒绝
      {L"Ctrl+", false, 0, 0},          // 缺主键
      {L"Ctrl+Alt+Nope", false, 0, 0},  // 未知键名
      // 2026-11-01（KI-281）：F 后必须整段是数字。修前 `_wtoi` 前缀解析会把这条**收下**并
      //   规范化成 `Ctrl+F1`（配置里写错一个字符，静默变成另一个键）。
      {L"Ctrl+F1xyz", false, 0, 0},
      {L"Ctrl+F2.5", false, 0, 0},
      // 重复修饰键：修前 mods 幂等 ⇒ `Ctrl+Ctrl+A` 被接受（错字被吞）。
      {L"Ctrl+Ctrl+A", false, 0, 0},
      {L"", false, 0, 0},
  };
  for (const auto& r : rows) {
    const HotkeySpec s = ParseHotkey(r.text);
    Check(std::wstring(L"A13 解析 ") + r.text, s.ok == r.ok,
          L"ok=" + std::to_wstring(s.ok) + L" mods=" + std::to_wstring(s.mods) +
              L" vk=" + std::to_wstring(s.vk));
    if (r.ok) {
      Check(std::wstring(L"A13 解析值 ") + r.text,
            (s.mods & (MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN)) == r.mods && s.vk == r.vk);
      // 规范化往返：Format(Parse(x)) 再 Parse 必须稳定
      const std::wstring canon = FormatHotkey(s);
      const HotkeySpec again = ParseHotkey(canon);
      Check(std::wstring(L"A13 规范化往返 ") + r.text, again.ok && again.vk == s.vk &&
                                                          (again.mods & ~MOD_NOREPEAT) ==
                                                              (s.mods & ~MOD_NOREPEAT),
            canon);
    }
  }
  Check(L"A13 默认键位可解析", ParseHotkey(kDefaultHotkey).ok);

  // ---- A13 附带：命令行分词（2026-11-01，KI-281）----
  //   修前只有"token 以引号开头"才剥引号 ⇒ `--config="C:\a b\f.json"` 在空格处断成两个
  //   token（值变成 `"C:\a`）。带空格的夹具/诊断路径解析全错，而错误形态是"路径不存在"，
  //   看起来像环境问题。
  {
    const mf::CmdLine c =
        mf::CmdLine::Parse(L"--config=\"C:\\a b\\f.json\" --trial --label=\"我的 文件夹\"");
    const std::wstring path = c.Get(L"config", L"");
    const std::wstring label = c.Get(L"label", L"");
    Check(L"A13 命令行：引号内的空格不切词", path == L"C:\\a b\\f.json", path);
    Check(L"A13 命令行：引号被剥掉（值里不含引号）",
          label == L"我的 文件夹" && path.find(L'"') == std::wstring::npos, label);
    Check(L"A13 命令行：无值开关不受影响", c.Has(L"trial"));
  }

  // ---- A13 附带：产品图标资源（2026-11-01，KI-287）----
  //   资源接线最容易"看着对但不生效"（.rc 没进 target / id 与源码不一致 / 图标文件缺失），
  //   而症状只是"托盘显示一个系统通用图标"，没人会当成 bug 报。
  {
    HICON ic = (HICON)LoadImageW(GetModuleHandleW(nullptr),
                                 MAKEINTRESOURCEW(mf::kAppIconResourceId), IMAGE_ICON, 0, 0,
                                 LR_DEFAULTCOLOR);
    Check(L"A13 产品图标资源已编入（资源 101 可加载）", ic != nullptr,
          L"id=" + std::to_wstring(mf::kAppIconResourceId));
    if (ic) DestroyIcon(ic);
  }
}

void TestHotkeyRegistration() {
  // 真实注册（用一个不太可能被占用的组合），然后**同键二次注册必须失败** ——
  //   这正是"冲突时提示改键"要覆盖的路径（A13）。
  const UINT mods = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
  const UINT vk = VK_F13;
  const bool first = RegisterHotKey(nullptr, 0xB6A1, mods, vk) != FALSE;
  Check(L"A13 首次注册热键成功（Ctrl+Alt+Shift+F13）", first);
  if (first) {
    const bool second = RegisterHotKey(nullptr, 0xB6A2, mods, vk) != FALSE;
    Check(L"A13 同键二次注册失败 = 冲突可判定", !second);
    UnregisterHotKey(nullptr, 0xB6A1);
    if (second) UnregisterHotKey(nullptr, 0xB6A2);
  }
}

void TestAutostart() {
  const std::wstring name = Autostart::kSelftestValueName;
  // 先清干净（上一次门禁可能被强杀打断）
  Autostart::SetEnabled(false, nullptr, name);

  std::wstring err;
  const bool on = Autostart::SetEnabled(true, &err, name);
  Check(L"A10 自启写入成功", on, err);
  std::wstring raw;
  const bool enabled = Autostart::IsEnabled(name, &raw);
  Check(L"A10 写后查询为启用", enabled, raw);
  Check(L"A10 命令是带引号的 exe 全路径",
        !raw.empty() && raw.front() == L'"' && raw.back() == L'"', raw);

  const bool off = Autostart::SetEnabled(false, &err, name);
  Check(L"A10 关闭成功", off, err);
  Check(L"A10 关闭后查询为未启用", !Autostart::IsEnabled(name));
  // 真实值名（MacFolder）**不动**：默认关 —— 门禁不能替用户打开自启
  Check(L"A10 门禁未触碰真实自启项", !Autostart::IsEnabled(Autostart::kValueName));
}

void TestMenus() {
  // 托盘 6 项（设计-v6 §7.10 / D6）
  const auto& tray = TrayHost::MenuLabels();
  Check(L"KI-039 托盘项数 = 6", tray.size() == 6, L"n=" + std::to_wstring(tray.size()));
  const wchar_t* wantTray[] = {L"显示全部", L"隐藏全部", L"新建文件夹", L"设置", L"关于", L"退出"};
  for (size_t i = 0; i < tray.size() && i < 6; ++i) {
    Check(L"KI-039 托盘项序[" + std::to_wstring(i) + L"]", tray[i] == wantTray[i], tray[i]);
  }

  // 面板 8 项（含固定/缩放模式切换项）
  const auto& panel = FolderWindow::PanelMenuLabels();
  Check(L"KI-039 面板项数 = 8", panel.size() == 8, L"n=" + std::to_wstring(panel.size()));
  const wchar_t* wantPanel[] = {L"展开/收起", L"切换为固定模式", L"新建程序文件夹", L"重命名",
                                L"排序方式", L"打开数据文件夹", L"设置", L"退出"};
  for (size_t i = 0; i < panel.size() && i < 8; ++i) {
    Check(L"KI-039 面板项序[" + std::to_wstring(i) + L"]", panel[i] == wantPanel[i], panel[i]);
  }
  {
    FolderWindow mw;
    const auto zoomLabels = mw.PanelMenuLabelsForState();
    mw.SetFixedMode(true, true);
    const auto fixedLabels = mw.PanelMenuLabelsForState();
    mw.SetFixedMode(false, true);
    const auto backLabels = mw.PanelMenuLabelsForState();
    Check(L"固定模式菜单动态文案随状态切换",
          zoomLabels.size() == 8 && zoomLabels[1] == L"切换为固定模式" &&
              fixedLabels.size() == 8 && fixedLabels[1] == L"切换为缩放模式" &&
              backLabels.size() == 8 && backLabels[1] == L"切换为固定模式");
    int hookedId = FolderWindow::kPanelMenuNone;
    mw.SetPanelMenuHook([&hookedId](int id) { hookedId = id; });
    Check(L"固定模式菜单项派发到 panelMenu 钩子",
          mw.InvokePanelMenuItem(FolderWindow::kPanelMenuToggleFixedMode) &&
              hookedId == FolderWindow::kPanelMenuToggleFixedMode);
  }

  // 条目菜单仍是 6 项（B5 冻结清单，别被 B6 改动波及）
  Check(L"A15 条目菜单仍为 6 项", FolderWindow::MenuLabels().size() == 6);
}

void TestFolderNaming() {
  AppConfig a;
  Check(L"B6 空配置 id = g-01", NextFolderId(a) == L"g-01", NextFolderId(a));
  Check(L"B6 空配置名 = 程序文件夹", NextFolderName(a) == L"程序文件夹", NextFolderName(a));

  a.folders.push_back(FolderConfig{});
  a.folders[0].id = L"g-01";
  a.folders[0].name = L"程序文件夹";
  Check(L"B6 已有 1 个 → 下一个 id = g-02", NextFolderId(a) == L"g-02", NextFolderId(a));
  Check(L"B6 已有 1 个 → 下一个名字含数字 2", NextFolderName(a).find(L"2") != std::wstring::npos,
        NextFolderName(a));

  a.folders.push_back(FolderConfig{});
  a.folders[1].id = L"g-07";
  Check(L"B6 按最大编号 +1（不按个数）", NextFolderId(a) == L"g-08", NextFolderId(a));

  // 非法 id（非 g-NN）不参与编号
  AppConfig b;
  b.folders.push_back(FolderConfig{});
  b.folders[0].id = L"custom";
  Check(L"B6 非 g-NN 的 id 不干扰编号", NextFolderId(b) == L"g-01", NextFolderId(b));

  // ---- KI-299（2026-12-02）：跨模态循环 / vector 扩容后必须按 id 重新定位 ----
  //   产品侧对应 main.cpp 的重命名分支：模态前缓存 &folders[i]，期间新建文件夹扩容 ⇒ UAF。
  //   ⚠ 破坏验证：把 FindFolderById 改成 `return app.folders.empty() ? nullptr : &app.folders[0]`
  //     ⇒ 下面前两条必须 FAIL / exit=2（若仍全绿就是假绿，得重定判据）。
  {
    AppConfig c;
    FolderConfig f1, f2, f3;
    f1.id = L"g-01"; f1.name = L"一";
    f2.id = L"g-07"; f2.name = L"二";
    f3.id = L"g-08"; f3.name = L"三";
    c.folders.push_back(f1);
    c.folders.push_back(f2);
    c.folders.push_back(f3);   // 模拟「重命名框打开期间新建文件夹」→ 扩容
    FolderConfig* p = FindFolderById(c, L"g-07");
    Check(L"KI-299 扩容后按 id 定位到正确的文件夹（不是首项）",
          p && p->id == L"g-07" && p->name == L"二");
    if (p) p->name = L"改名";
    Check(L"KI-299 改名落在 id 对应项，其余两项不受影响",
          c.folders[0].name == L"一" && c.folders[1].name == L"改名" &&
          c.folders[2].name == L"三");
    Check(L"KI-299 找不到的 id 返回 nullptr（不回落首项）",
          FindFolderById(c, L"g-99") == nullptr);
    Check(L"KI-299 空 id 返回 nullptr", FindFolderById(c, L"") == nullptr);
  }
}

void TestGridText() {
  Check(L"D2 3x3", GridFromText(L"3x3").cols == 3 && GridFromText(L"3x3").rows == 3);
  Check(L"D2 4x4", GridFromText(L"4x4").cols == 4 && GridFromText(L"4x4").rows == 4);
  Check(L"D2 5x4", GridFromText(L"5x4").cols == 5 && GridFromText(L"5x4").rows == 4);
  const GridSpec bad = GridFromText(L"9x9", GridSpec{3, 3});
  Check(L"D2 非法容量回落 fallback", bad.cols == 3 && bad.rows == 3,
        std::to_wstring(bad.cols) + L"x" + std::to_wstring(bad.rows));
}

// ---- B6 复检补的**接线层**门禁（KI-202）----
//   为什么必须单列：B6 的三支门禁都在验"数据层 / 纯函数"（配置往返、菜单文案、热键解析），
//   **没有任何一条**验证"多文件夹时，每个窗口的落盘钩子真的写到自己那一份"。
//   这正是 KI-092 家族（接线层盲区）的形状：把钩子里的 `folders[i]` 写成 `folders[0]`，
//   门禁会全绿，而两个文件夹的条目会互相覆盖。
//   做法：两个真窗口 + 各自的 persist 钩子 → 在 w0 上触发面板菜单「按名称排序」→ 落盘 →
//   重新 Load 断言 **w0 变了、w1 一点没动**。
void TestMultiFolderWiring(bool injectBreak) {
  const std::wstring sandbox = MakeSandbox(L"wiring");
  const std::wstring cfgPath = sandbox + L"\\folders.json";
  ConfigStore store;
  store.path = cfgPath;
  std::wstring err;
  store.Load(&err);
  store.EnsurePrimaryFolder().id = L"g-01";
  {
    FolderConfig f2;
    f2.id = L"g-02";
    f2.name = L"B";
    f2.label = L"B";
    store.cfg.folders.push_back(f2);
  }
  // ⚠ 两个文件夹的条目必须**先落到磁盘**：SetModel 只是设置内存模型，不会触发 persist
  //   （产品里"未配置 ≠ 空配置"，首次不改动就不写盘）。若不给 folders[1] 预置条目，
  //   这条断言会退化成"空 == 空"，测不出"钩子绑错文件夹"。
  auto seed = [](FolderConfig* f, std::initializer_list<const wchar_t*> names) {
    f->items.clear();
    int i = 0;
    for (const wchar_t* n : names) {
      ConfigItem ci;
      ci.path = std::wstring(L"C:////tmp////") + n + L".exe";
      ci.order = i++;
      ci.display = n;
      f->items.push_back(std::move(ci));
    }
    f->hasItems = true;
    NormalizeItems(f);
  };
  seed(&store.cfg.folders[0], {L"c", L"a"});
  seed(&store.cfg.folders[1], {L"x", L"y"});
  Check(L"KI-202 夹具落盘（两个文件夹各有 2 项）", store.SaveAtomic(&err), err);

  FolderWindow w0, w1;
  const HINSTANCE hInst = GetModuleHandleW(nullptr);
  const bool c0 = w0.Create(hInst, 360, 260);
  const bool c1 = w1.Create(hInst, 620, 260);
  Check(L"KI-202 两个文件夹各建一条窗口", c0 && c1);
  if (!c0 || !c1) return;

  auto mk = [](const wchar_t* path, const wchar_t* name) {
    b5::Item it;
    it.path = path;
    it.display = name;
    it.sourcePath = path;
    return it;
  };
  // w0：故意给**逆序**名字，排序后应当变
  w0.SetModel({mk(L"C:////tmp////c.exe", L"c"), mk(L"C:////tmp////a.exe", L"a")}, L"C:////owned0");
  w1.SetModel({mk(L"C:////tmp////x.exe", L"x"), mk(L"C:////tmp////y.exe", L"y")}, L"C:////owned1");

  // 产品同款钩子：按索引抓自己的那份配置
  w0.SetPersistHook([&store] { return &store.cfg.folders[0]; },
                    [&store, &err] { return store.SaveAtomic(&err); });
  w1.SetPersistHook([&store] { return &store.cfg.folders[1]; },
                    [&store, &err] { return store.SaveAtomic(&err); });

  // 触发 w0 的落盘（走**产品同一条**面板菜单路径：排序 → ApplyModelAndPersist）
  const bool invoked = w0.InvokePanelMenuItem(FolderWindow::kPanelMenuSortByName);
  Check(L"KI-202 面板菜单「按名称排序」可执行并落盘", invoked);

  ConfigStore re;
  re.path = cfgPath;
  const bool loaded = re.Load(&err);
  Check(L"KI-202 落盘后可重新载入", loaded, err);
  if (!loaded || re.cfg.folders.size() < 2) {
    Check(L"KI-202 两个文件夹都在", false, L"n=" + std::to_wstring(re.cfg.folders.size()));
    return;
  }
  const auto& f0 = re.cfg.folders[0].items;
  const auto& f1 = re.cfg.folders[1].items;
  const bool f0Sorted = f0.size() == 2 && f0[0].display == L"a" && f0[1].display == L"c";
  const bool f1Untouched = f1.size() == 2 && f1[0].display == L"x" && f1[1].display == L"y";
  Check(L"KI-202 排序只改 w0 的条目（a,c）", injectBreak ? !f0Sorted : f0Sorted,
        f0.size() == 2 ? (f0[0].display + L"," + f0[1].display) : L"n=" + std::to_wstring(f0.size()));
  Check(L"KI-202 **另一个文件夹一点没动**（x,y）", injectBreak ? !f1Untouched : f1Untouched,
        f1.size() == 2 ? (f1[0].display + L"," + f1[1].display) : L"n=" + std::to_wstring(f1.size()));

  w0.Destroy();
  w1.Destroy();
}

}  // namespace

// ---- KI-291（2026-11-30）：单实例服务管道真的能建出来 ----
//   这条断言走产品**同一条** create 实现，只把名字换成一次性的 —— 避免与"用户正开着的实例"抢名字。
void TestSingleInstancePipe() {
  std::wstring err;
  const std::wstring name = L"\\\\.\\pipe\\MacFolder.SelfTest-" +
                            std::to_wstring(GetCurrentProcessId());
  Check(L"KI-291 单实例管道仅授权当前账户并验证本机连接",
        SingleInstance::CreateServerPipeForTest(name, &err), err);
}

int RunTestApp(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"app-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-app 开始，输出目录: " + dir + (injectBreak ? L"（破坏模式）" : L""));
  g_table += L"# B6 test-app 判定表（A13 热键 / A10 自启 / KI-039 菜单冻结 / 命名与网格）\n";
  if (injectBreak) g_table += L"> 破坏模式：故意把托盘第 6 项写错，用于证明判定表会红\n";

  TestHotkey();
  TestHotkeyRegistration();
  TestAutostart();

  if (injectBreak) {
    // 门禁 0：故意错期望（正确第 6 项是"退出"）
    const auto& tray = TrayHost::MenuLabels();
    Check(L"KI-039 破坏模式：托盘第 6 项应为 \"退出\"",
          tray.size() == 6 && tray[5] == L"这不是退出");
  } else {
    TestMenus();
  }
  TestFolderNaming();
  TestGridText();
  TestSingleInstancePipe();
  TestMultiFolderWiring(injectBreak);

  const auto command = Autostart::CurrentCommand();
  Check(L"A10 自启命令包含带引号的当前可执行文件路径",
        command.size() > 2 && command.size() <= 32769 && command.front() == L'"' &&
        command.back() == L'"' &&
        GetFileAttributesW(command.substr(1, command.size() - 2).c_str()) != INVALID_FILE_ATTRIBUTES);
  TrayHost uninitialized;
  Check(L"未初始化托盘时恢复安全失败", !uninitialized.Restore() && !uninitialized.created());
  Check(L"A13 拒绝功能键内的加号", !ParseHotkey(L"Ctrl+F+1").ok);
  Check(L"A13 拒绝功能键内的空格", !ParseHotkey(L"Ctrl+F 1").ok);
  Check(L"A13 拒绝功能键前导零", !ParseHotkey(L"Ctrl+F01").ok);
  Check(L"DPI 负坐标对称取整，零 DPI 按 96 处理",
        DipToPx(-10, 96) == -10 && DipToPx(-10, 144) == -15 && PxToDip(-15, 144) == -10 &&
        DipToPx(-1, 144) == -2 && DipToPx(-10, 0) == -10 && PxToDip(10, 0) == 10);
  const auto unchanged = [](int width, int stride, float sat) {
    const std::vector<uint8_t> original{10, 80, 200, 255};
    auto pixels = original;
    Saturate(pixels.data(), width, 1, stride, sat);
    return pixels == original;
  };
  Check(L"Saturate 对零宽、过短行距和 NaN 保持像素不变",
        unchanged(0, 4, 0.0f) && unchanged(1, 3, 0.0f) &&
        unchanged(1, 4, std::numeric_limits<float>::quiet_NaN()));

  // B14-03：本地 .lnk 指向离线 UNC 共享（目标或图标路径）必须跳过同步属性查询与提图
  {
    const std::wstring sb = MakeSandbox(L"b14-icon-net");
    auto createLnk = [](const std::wstring& lnkPath, const wchar_t* target, const wchar_t* icon) {
      IShellLinkW* sl = nullptr;
      HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&sl));
      if (FAILED(hr) || !sl) return false;
      bool ok = SUCCEEDED(sl->SetPath(target));
      if (ok && icon && icon[0]) ok = SUCCEEDED(sl->SetIconLocation(icon, 0));
      IPersistFile* pf = nullptr;
      if (ok && SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && pf) {
        ok = SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
        pf->Release();
      } else {
        ok = false;
      }
      sl->Release();
      return ok;
    };

    const std::wstring netTargetLnk = sb + L"\\net-target.lnk";
    const std::wstring netIconLnk = sb + L"\\net-icon.lnk";
    const bool mk1 = createLnk(netTargetLnk, L"\\\\192.0.2.1\\offline\\app.exe", nullptr);
    const bool mk2 = createLnk(netIconLnk, L"C:\\Windows\\System32\\notepad.exe",
                               L"\\\\192.0.2.1\\offline\\app.ico");
    IconService icons(sb + L"\\cache");
    IconService::ResetNetworkAttrQueriesForTest();
    const IconResult r1 = mk1 ? icons.GetPng(netTargetLnk, 64) : IconResult{};
    const int q1 = IconService::NetworkAttrQueriesForTest();
    Check(L"B14-03 本地 .lnk 指向网络目标时跳过同步属性查询与提图",
          mk1 && !r1.ok && r1.pngPath.empty() && q1 == 0,
          L"mk=" + std::to_wstring((int)mk1) + L" q=" + std::to_wstring(q1));

    IconService::ResetNetworkAttrQueriesForTest();
    const IconResult r2 = mk2 ? icons.GetPng(netIconLnk, 64) : IconResult{};
    const int q2 = IconService::NetworkAttrQueriesForTest();
    Check(L"B14-03 本地 .lnk 图标指向网络路径时跳过同步提图",
          mk2 && !r2.ok && r2.pngPath.empty() && q2 == 0,
          L"mk=" + std::to_wstring((int)mk2) + L" q=" + std::to_wstring(q2));
  }

  g_table += L"\n# 汇总: checks=" + std::to_wstring(g_checks) + L" fail=" +
             std::to_wstring(g_bad) + L"\n";
  WriteReport(dir, L"B6-test-app.md", g_table);
  Log::Info(L"test-app 结束: checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

// ===========================================================================
// --save-loop（A5 的子进程）
// ===========================================================================
int RunSaveLoop(const std::wstring& dir, const std::wstring& readyEvent, bool delayedStart) {
  if (dir.empty()) {
    Log::Error(L"--save-loop 需要目录参数");
    return 2;
  }
  // 命令行分词**不剥引号**（CmdLine::Tokenize 按空白切），所以这里兜一层：
  //   实测父进程传 `--save-loop="<带引号的目录>"` 时 dir 会带上引号 ⇒ CreateDirectory 失败 ⇒
  //   子进程一次都没写成，A5 变成"验证一个没在写的进程"（差点成为永不失败的夹具）。
  std::wstring clean = dir;
  if (clean.size() >= 2 && clean.front() == L'"' && clean.back() == L'"') {
    clean = clean.substr(1, clean.size() - 2);
  }
  CreateDirectoryW(clean.c_str(), nullptr);
  const std::wstring& useDir = clean;
  ConfigStore s;
  s.path = useDir + L"\\folders.json";
  std::wstring err;
  s.Load(&err);   // 不存在 = 首次运行 → 默认 g-01

  // A5 夹具刻意**放大写窗口**：条目越多，单次保存耗时越长，"被杀在写中间"的概率越高。
  //   复检实测（known-issues §60 KI-201）：小配置下 10 轮里只有约 2 轮落在损坏窗口，
  //   把写入故意改成非原子后 A5 仍能偶尔全绿；放大到 600 项后损坏窗口成为主要相位。
  //   600 项 ≈ 60KB，远低于 ConfigStore 的 1MiB 读上限。
  if (!s.cfg.folders.empty() && !s.cfg.folders[0].hasItems) {
    auto& f = s.cfg.folders[0];
    f.items.clear();
    f.items.reserve(600);
    for (int k = 0; k < 600; ++k) {
      ConfigItem ci;
      ci.path = L"C:\\Windows\\System32\\notepad.exe";
      ci.order = k;
      ci.display = L"item-" + std::to_wstring(k);
      f.items.push_back(std::move(ci));
    }
    f.hasItems = true;
  }

  // KI-307：首轮刻意超过旧的 400ms 宽限，验证慢启动不再空跑。
  if (delayedStart) Sleep(550);
  int tick = 0;
  for (;;) {
    if (s.cfg.folders.empty()) s.EnsurePrimaryFolder();
    s.cfg.folders[0].positions.clear();
    // 每轮把 tick 写进坐标 + 一个字符串字段：便于父进程判断"文件内容完整且可解析"
    s.cfg.folders[0].positions.emplace_back(L"\\\\.\\DISPLAY1", Position{tick, tick * 2});
    s.cfg.folders[0].name = L"crash-" + std::to_wstring(tick);
    s.cfg.settings.glassStrength = (double)(tick % 100) / 100.0;
    if (!s.SaveAtomic(&err)) return 3;
    if (tick == 0 && !readyEvent.empty()) {
      HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, readyEvent.c_str());
      if (!ready) return 4;
      const BOOL signalled = SetEvent(ready);
      CloseHandle(ready);
      if (!signalled) return 4;
    }
    ++tick;
  }
  return 0;   // 不可达：子进程只会被父进程强杀
}

// ===========================================================================
// --test-crash（A5：强杀 16 次后零丢失）
// ===========================================================================
int RunTestCrash(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"crash-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-crash 开始，输出目录: " + dir + (injectBreak ? L"（破坏模式）" : L""));
  g_table += L"# A5 强杀 16 次后配置零丢失（真实子进程 + TerminateProcess）\n";

  const std::wstring sandbox = MakeSandbox(L"crash");
  const std::wstring cfgPath = sandbox + L"\\folders.json";

  wchar_t exe[MAX_PATH]{};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  const std::wstring exePath = exe;

  // 先写一份基线配置（父进程视角的"已知良好"）——**带坐标**，
  //   这样即便第一轮子进程还没来得及写就被杀，文件本身也是完整的（对照基线）。
  {
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    s.Load(&err);
    s.cfg.folders[0].positions.clear();
    s.cfg.folders[0].positions.emplace_back(L"\\\\.\\DISPLAY1", Position{0, 0});
    s.SaveAtomic(&err);
  }
  int roundsWithWrite = 0;   // 有几次杀之前子进程**真的写过**（防止夹具变成"永不失败"）

  // 轮数 10 → 16（B6 复检）：10 轮时对"非原子写"这种只在部分相位暴露的缺陷，
  //   破坏实验 3 次里有 1 次全绿；加到 16 轮并把杀点偏移步长改成 11ms（与写周期互质）后 3/3 报红。
  const int rounds = 16;
  int survived = 0;
  int readyRounds = 0;
  bool delayedReady = false;
  for (int i = 0; i < rounds; ++i) {
    // 每轮独立事件，旧配置里的 crash-N 不能作为本轮子进程写入的证据。
    const auto eventName = L"Local\\MacFolder-A5-" + std::to_wstring(GetCurrentProcessId()) +
                           L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(i);
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
    if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) {
      if (ready) CloseHandle(ready);
      Check(L"A5 创建独立首次写入事件", false, eventName);
      continue;
    }
    const auto begin = GetTickCount64();
    const std::wstring cmd = L"\"" + exePath + L"\" --save-loop=\"" + sandbox +
                             L"\" --first-save=" + eventName + (i == 0 ? L" --slow-first-save" : L"");
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmd;
    const BOOL started = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (!started) {
      const auto why = LastErrorText();
      CloseHandle(ready);
      Check(L"A5 第 " + std::to_wstring(i + 1) + L" 次子进程启动", false, why);
      continue;
    }
    CloseHandle(pi.hThread);
    const HANDLE events[] = {ready, pi.hProcess};
    const DWORD wait = WaitForMultipleObjects(2, events, FALSE, 10000);
    const auto elapsed = GetTickCount64() - begin;
    CloseHandle(ready);
    const bool wrote = wait == WAIT_OBJECT_0;
    if (wrote) {
      ++readyRounds;
      if (i == 0) delayedReady = elapsed >= 500;
    }
    // KI-201：只同步首次成功，后续仍按不同偏移扫写入相位，不轮询文件。
    const DWORD offsetMs = 10 + (DWORD)((i * 11 + 7) % 140);
    const bool running = wrote && WaitForSingleObject(pi.hProcess, offsetMs) == WAIT_TIMEOUT;
    const bool killed = TerminateProcess(pi.hProcess, 0xDEAD) != FALSE;
    const bool stopped = WaitForSingleObject(pi.hProcess, 2000) == WAIT_OBJECT_0;
    CloseHandle(pi.hProcess);
    Row(L"A5 第 " + std::to_wstring(i + 1) + L" 轮首次保存等待 " + std::to_wstring(elapsed) +
        L"ms，偏移 " + std::to_wstring(offsetMs) + L"ms");
    if (!running || !killed || !stopped) {
      Check(L"A5 第 " + std::to_wstring(i + 1) + L" 轮夹具失败", false,
            wait == WAIT_TIMEOUT ? L"首次保存超时" :
            wait == WAIT_FAILED ? L"等待事件失败" :
            !running ? L"子进程提前退出" : L"终止子进程失败");
      if (!stopped) break;
      continue;
    }

    if (injectBreak && i == rounds - 1) {
      // 门禁 0：把文件截断成半截，验证"这套判定真的能发现损坏"。
      //   如果不做这一步，一个永远返回 PASS 的夹具也能让 A5 看起来"通过"。
      // 不再用"截断成一半"：复检实测它在杀进程之后**可能静默失败**（SetEndOfFile 返回被忽略），
      //   于是破坏模式反而全绿 —— 那等于门禁 0 自己假绿。改成**写入确定不合法的内容**。
      HANDLE h = CreateFileW(cfgPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        const char junk[] = "{ \"schema\": 2, \"folders\": [  <-- 故意坏在这里";
        DWORD w = 0;
        WriteFile(h, junk, (DWORD)(sizeof(junk) - 1), &w, nullptr);
        FlushFileBuffers(h);
        CloseHandle(h);
        Log::Warn(L"[b6] 破坏模式：已把配置改写成不合法的 JSON");
      }
    }

    // Load 会清理残留临时文件，先记录强杀现场，区分慢启动与替换中断。
    const bool primary = GetFileAttributesW(cfgPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool backup = GetFileAttributesW((cfgPath + L".bak").c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool partial = HasTmpLeftover(sandbox);
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    const bool ok = s.Load(&err);
    // 缺文件会返回默认配置，单独记录是否找到了写入标记。
    const bool marker = ok && !s.cfg.folders.empty() && s.cfg.folders[0].name.rfind(L"crash-", 0) == 0;
    const bool sane = marker && s.cfg.schema == 3;
    if (marker) {
      ++roundsWithWrite;
    } else {
      Row(L"A5 第 " + std::to_wstring(i + 1) + L" 轮未读到写入标记，主文件=" +
          std::to_wstring(primary) + L" 备份=" + std::to_wstring(backup) +
          L" 临时文件=" + std::to_wstring(partial));
    }
    if (!primary && marker) Row(L"A5 主文件缺失，成功从备份恢复写入标记");
    if (sane) ++survived;
    Check(L"A5 第 " + std::to_wstring(i + 1) + L" 次强杀后可解析且字段完整", sane,
          ok ? (L"folders=" + std::to_wstring(s.cfg.folders.size())) : err);
  }

  Check(L"A5 慢启动超过 400ms 仍收到首次保存信号", delayedReady);
  Check(L"A5 每轮均确认首次保存", readyRounds == rounds,
        std::to_wstring(readyRounds) + L"/" + std::to_wstring(rounds));
  Check(L"A5 全部轮次存活", survived == rounds,
        std::to_wstring(survived) + L"/" + std::to_wstring(rounds));
  if (injectBreak) {
    // 破坏模式只做破坏，不做"是否真的写过"的断言（截断会覆盖掉 crash-N 标记）
  } else {
    // 反"永不失败的夹具"：至少多数轮次被杀前**真的写过**，否则"零丢失"是空话。
    //   继续按原阈值独立验证磁盘内容，事件本身无法证明文件可读。
    Check(L"A5 多数轮次强杀后可读写入标记", roundsWithWrite * 10 >= rounds * 7,
          std::to_wstring(roundsWithWrite) + L"/" + std::to_wstring(rounds));
  }

  // 崩溃遗留的临时文件：下一次 Load 会清掉（单实例保证没有第二个写者）
  {
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    s.Load(&err);
    Check(L"A5 崩溃遗留的 .tmp 已被清理", !HasTmpLeftover(sandbox));
  }

  g_table += L"\n# 汇总: checks=" + std::to_wstring(g_checks) + L" fail=" +
             std::to_wstring(g_bad) + L"\n";
  WriteReport(dir, L"B6-test-crash.md", g_table);
  Log::Info(L"test-crash 结束: checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

}  // namespace mf
