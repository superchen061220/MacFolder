// MacFolder · probe/ProbeB6.cpp
// B6（2026-10-21）验收探针：`--test-config` / `--test-app` / `--test-crash`（+ A5 子进程 `--save-loop`）
//
// 为什么单独一支：
//   B6 验的是**配置契约与进程级行为**（schema 迁移 / settings 校验 / 多文件夹 / 原子写 / 热键 / 自启 /
//   菜单冻结清单），与渲染/动画/拖放都无关。塞进 ProbeWidget 会让每条断言都得先跑一分钟动画；
//   塞进 ProbeB5 会让"落盘"与"条目操作"两种失败混在一张表里。
//
// 逐条对齐批次计划 B6 卡与 §E 验收表：
//   A5  强杀 10 次后零丢失           → Crash 段（真实子进程 + TerminateProcess）
//   A13 热键注册/冲突/改键提示        → App 段（RegisterHotKey 真实注册 + 同键二次注册必失败）
//   KI-032 schema 1→2 迁移           → Config 段（v1 样例 + 三类对抗输入 + 备份/写回）
//   KI-038 settings 十字段           → Config 段（默认值 / 往返 / 非法值回落 + 原值入日志）
//   KI-039 菜单清单冻结              → App 段（托盘 6 项 / 面板 7 项的项数与项序）
//   D4   自启默认关                  → App 段（独立值名往返，不动真实自启项）
//
// 全部**程序内驱动**：不注入键鼠、不投递合成输入、不动他人窗口（附录 C）。
// 退出码：0 = 全过；2 = 有 FAIL。`--*-break` 为门禁 0 的故意破坏（证明夹具真的会红）。

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "app/Autostart.h"
#include "app/TrayHost.h"
#include "common/Hotkey.h"
#include "common/Log.h"
#include "common/Util.h"
#include "config/ConfigStore.h"
#include "probe/Probes.h"
#include "ui/FolderWindow.h"
#include "ui/LayoutEngine.h"

namespace mf {
namespace {

int g_bad = 0;
int g_checks = 0;
std::wstring g_table;

void Row(const std::wstring& s) { g_table += s + L"\n"; }

void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
  ++g_checks;
  if (cond) {
    Row(L"OK   " + name + L"  " + detail);
  } else {
    ++g_bad;
    Row(L"FAIL " + name + L"  " + detail);
  }
  Log::Info((cond ? L"[b6] OK   " : L"[b6] FAIL ") + name + L" " + detail);
}

bool WriteReport(const std::wstring& dir, const std::wstring& file, const std::wstring& text) {
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring path = dir + L"\\" + file;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    Log::Error(std::wstring(L"[b6] 报告写不出来: ") + LastErrorText() + L"  path=" + path);
    return false;
  }
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0,
                                        nullptr, nullptr);
  std::string u8((size_t)(bytes > 0 ? bytes : 0), '\0');
  if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), u8.data(), bytes,
                                     nullptr, nullptr);
  DWORD w = 0;
  BOOL ok = WriteFile(h, u8.data(), (DWORD)u8.size(), &w, nullptr);
  CloseHandle(h);
  return ok && w == u8.size();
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
               L"theme=%s glass=%.3f expand=%s grid=%s collapse=%d hotkey=%s coexist=%d "
               L"portable=%d onboard=%d autostart=%d",
               s.theme.c_str(), s.glassStrength, s.expand.c_str(), s.grid.c_str(),
               (int)s.collapseAfterLaunch, s.hotkey.c_str(), (int)s.coexistWarn, (int)s.portable,
               (int)s.onboardingDone, (int)s.autostart);
  return buf;
}

bool SettingsEqual(const Settings& a, const Settings& b) {
  return a.theme == b.theme && a.glassStrength == b.glassStrength && a.expand == b.expand &&
         a.grid == b.grid && a.collapseAfterLaunch == b.collapseAfterLaunch && a.hotkey == b.hotkey &&
         a.coexistWarn == b.coexistWarn && a.portable == b.portable &&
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
  g_table += L"# B6 test-config 判定表（KI-032 迁移 / KI-038 settings 十字段 / 原子写）\n";
  if (injectBreak) g_table += L"> 破坏模式：故意改错期望值，用于证明这套判定表会红\n";

  const std::wstring sandbox = MakeSandbox(L"config");
  const std::wstring cfgPath = sandbox + L"\\folders.json";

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
    if (injectBreak) d.theme = L"dark";   // 门禁 0：故意把默认主题写错
    Check(L"S1 settings 十字段缺省值", SettingsEqual(s.cfg.settings, d), SettingsDump(s.cfg.settings));
    Check(L"S1 folders 数量", s.cfg.folders.size() == 1,
          L"n=" + std::to_wstring(s.cfg.folders.size()));
  }

  // ---- S2：十字段往返（非默认值）+ 多文件夹不串味 ----
  {
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    if (!s.Load(&err)) Check(L"S2 前置载入", false, err);
    s.cfg.settings.theme = L"dark";
    s.cfg.settings.glassStrength = 0.25;
    s.cfg.settings.expand = L"right";
    s.cfg.settings.grid = L"5x4";
    s.cfg.settings.collapseAfterLaunch = true;
    s.cfg.settings.hotkey = L"Ctrl+Shift+F5";
    s.cfg.settings.coexistWarn = false;
    s.cfg.settings.portable = true;
    s.cfg.settings.onboardingDone = true;
    s.cfg.settings.autostart = false;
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
    Check(L"S2 settings 十字段往返", SettingsEqual(r.cfg.settings, s.cfg.settings),
          SettingsDump(r.cfg.settings));
    Check(L"S2 多文件夹数量", r.cfg.folders.size() == 2,
          L"n=" + std::to_wstring(r.cfg.folders.size()));
    bool posOk = r.cfg.folders.size() == 2 && r.cfg.folders[0].positions.size() == 2 &&
                 r.cfg.folders[1].positions.size() == 1;
    Check(L"S2 每文件夹 positions 不串", posOk);
    Check(L"S2 items 跟随各自的文件夹",
          r.cfg.folders.size() == 2 && r.cfg.folders[1].hasItems &&
              r.cfg.folders[1].items.size() == 1 && r.cfg.folders[1].items[0].path == L"C:\\b.lnk");
    Check(L"S2 写出的文件是 schema 2 + settings + folders", [&] {
      std::string bytes;
      if (!ReadAllBytes(cfgPath, &bytes)) return false;
      return bytes.find("\"schema\": 2") != std::string::npos &&
             bytes.find("\"settings\"") != std::string::npos &&
             bytes.find("\"folders\"") != std::string::npos;
    }());
  }

  // ---- S3：非法值回落 + **原值入日志**（纪律 3）----
  {
    const std::wstring token = L"B6ILLEGAL" + std::to_wstring(GetCurrentProcessId());
    const std::string json =
        "{\"schema\":2,\"settings\":{\"theme\":\"" + Utf8(token) +
        "\",\"glassStrength\":5,\"expand\":\"up\",\"grid\":\"9x9\",\"hotkey\":\"Space\","
        "\"collapseAfterLaunch\":\"yes\",\"coexistWarn\":0},\"folders\":[]}";
    Check(L"S3 夹具写盘", WriteTextFile(cfgPath, json));
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    const bool ok = s.Load(&err);
    Check(L"S3 非法值不导致载入失败", ok, err);
    Settings d;
    Check(L"S3 非法 theme 回落 auto", s.cfg.settings.theme == d.theme, s.cfg.settings.theme);
    Check(L"S3 glassStrength 越界回落 0.5", s.cfg.settings.glassStrength == 0.5);
    Check(L"S3 非法 expand 回落 down", s.cfg.settings.expand == L"down");
    Check(L"S3 非法 grid 回落 3x3", s.cfg.settings.grid == L"3x3");
    Check(L"S3 非法 hotkey 回落默认", s.cfg.settings.hotkey == kDefaultHotkey, s.cfg.settings.hotkey);
    Check(L"S3 类型错误 collapseAfterLaunch 回落 false", !s.cfg.settings.collapseAfterLaunch);
    Check(L"S3 类型错误 coexistWarn 回落 true", s.cfg.settings.coexistWarn);
    Check(L"S3 原值进了日志（不是静默丢弃）", LogContains(token), token);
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
    Check(L"S4 迁移后 schema=2", s.cfg.schema == 2);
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
    Check(L"S4 appearance.expand 保留", s.cfg.folders.size() == 1 &&
                                            s.cfg.folders[0].expand == L"right");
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
    Check(L"S4 磁盘上已是 schema 2 + folders[]",
          after.find("\"schema\": 2") != std::string::npos &&
              after.find("\"folders\"") != std::string::npos &&
              after.find("\"monitor\"") == std::string::npos);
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

  // 面板 7 项（设计-v6 §3 冻结清单）
  const auto& panel = FolderWindow::PanelMenuLabels();
  Check(L"KI-039 面板项数 = 7", panel.size() == 7, L"n=" + std::to_wstring(panel.size()));
  const wchar_t* wantPanel[] = {L"展开/收起", L"新建程序文件夹", L"重命名", L"排序方式",
                                L"打开数据文件夹", L"设置", L"退出"};
  for (size_t i = 0; i < panel.size() && i < 7; ++i) {
    Check(L"KI-039 面板项序[" + std::to_wstring(i) + L"]", panel[i] == wantPanel[i], panel[i]);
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
}

void TestGridText() {
  Check(L"D2 3x3", GridFromText(L"3x3").cols == 3 && GridFromText(L"3x3").rows == 3);
  Check(L"D2 4x4", GridFromText(L"4x4").cols == 4 && GridFromText(L"4x4").rows == 4);
  Check(L"D2 5x4", GridFromText(L"5x4").cols == 5 && GridFromText(L"5x4").rows == 4);
  const GridSpec bad = GridFromText(L"9x9", GridSpec{3, 3});
  Check(L"D2 非法容量回落 fallback", bad.cols == 3 && bad.rows == 3,
        std::to_wstring(bad.cols) + L"x" + std::to_wstring(bad.rows));
}

}  // namespace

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
int RunSaveLoop(const std::wstring& dir) {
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

  int tick = 0;
  for (;;) {
    if (s.cfg.folders.empty()) s.EnsurePrimaryFolder();
    s.cfg.folders[0].positions.clear();
    // 每轮把 tick 写进坐标 + 一个字符串字段：便于父进程判断"文件内容完整且可解析"
    s.cfg.folders[0].positions.emplace_back(L"\\\\.\\DISPLAY1", Position{tick, tick * 2});
    s.cfg.folders[0].name = L"crash-" + std::to_wstring(tick);
    s.cfg.settings.glassStrength = (double)(tick % 100) / 100.0;
    s.SaveAtomic(&err);
    ++tick;
  }
  return 0;   // 不可达：子进程只会被父进程强杀
}

// ===========================================================================
// --test-crash（A5：强杀 10 次后零丢失）
// ===========================================================================
int RunTestCrash(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"crash-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-crash 开始，输出目录: " + dir + (injectBreak ? L"（破坏模式）" : L""));
  g_table += L"# A5 强杀 10 次后配置零丢失（真实子进程 + TerminateProcess）\n";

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

  const int rounds = 10;
  int survived = 0;
  for (int i = 0; i < rounds; ++i) {
    // ⚠ 只给 **exe 路径**加引号（可能含空格）；参数值不加引号 ——
    //   Tokenize 不剥引号，加了会把引号当成路径的一部分。
    const std::wstring cmd = L"\"" + exePath + L"\" --save-loop=" + sandbox;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmd;
    const BOOL started = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (!started) {
      Check(L"A5 第 " + std::to_wstring(i + 1) + L" 次子进程启动", false, LastErrorText());
      continue;
    }
    // 等到"子进程真的写过一次"再杀（最多 3s），然后随机再等 5–40ms 让它进入下一次写。
    //   ⚠ 第一版用固定 40–120ms：实测子进程还在初始化就被杀，10 次全绿也证明不了任何事；
    //   改成固定 120–320ms 后仍有一轮没写成 ⇒ 必须**按状态等**，不能按时长猜。
    bool wrote = false;
    const ULONGLONG deadline = GetTickCount64() + 3000;
    while (GetTickCount64() < deadline) {
      if (FileHasCrashMarker(cfgPath)) {
        wrote = true;
        break;
      }
      if (WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0) break;   // 子进程提前退出
      Sleep(5);
    }
    const DWORD extraMs = 5 + (DWORD)((GetTickCount64() + (unsigned)i * 37) % 36);
    if (wrote) WaitForSingleObject(pi.hProcess, extraMs);
    TerminateProcess(pi.hProcess, 0xDEAD);
    WaitForSingleObject(pi.hProcess, 2000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (injectBreak && i == rounds - 1) {
      // 门禁 0：把文件截断成半截，验证"这套判定真的能发现损坏"。
      //   如果不做这一步，一个永远返回 PASS 的夹具也能让 A5 看起来"通过"。
      HANDLE h = CreateFileW(cfgPath.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{};
        GetFileSizeEx(h, &sz);
        LARGE_INTEGER cut{};
        cut.QuadPart = sz.QuadPart / 2;
        SetFilePointerEx(h, cut, nullptr, FILE_BEGIN);
        SetEndOfFile(h);
        CloseHandle(h);
        Log::Warn(L"[b6] 破坏模式：已把配置截断成半截");
      }
    }

    // 校验：Load 必须成功，且字段完整（不要求 tick 连续 —— 被杀时最后一条可能没写成）
    ConfigStore s;
    s.path = cfgPath;
    std::wstring err;
    const bool ok = s.Load(&err);
    const bool sane = ok && s.cfg.folders.size() >= 1 && s.cfg.schema == 2;
    if (ok && !s.cfg.folders.empty() && s.cfg.folders[0].name.rfind(L"crash-", 0) == 0) {
      ++roundsWithWrite;
    }
    if (sane) ++survived;
    Check(L"A5 第 " + std::to_wstring(i + 1) + L" 次强杀后可解析且字段完整", sane,
          ok ? (L"folders=" + std::to_wstring(s.cfg.folders.size())) : err);
  }

  Check(L"A5 10 次全部存活", survived == rounds,
        std::to_wstring(survived) + L"/" + std::to_wstring(rounds));
  if (injectBreak) {
    // 破坏模式只做破坏，不做"是否真的写过"的断言（截断会覆盖掉 crash-N 标记）
  } else {
    // 反"永不失败的夹具"：子进程必须在被杀前**真的写过**，否则"零丢失"是空话
    Check(L"A5 每轮子进程都真的写过（夹具不是空跑）", roundsWithWrite == rounds,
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
