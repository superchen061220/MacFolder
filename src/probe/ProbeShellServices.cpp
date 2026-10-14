// MacFolder · probe/ProbeShellServices.cpp
// B2′ 三探针：
//  · RunProbeIcons(outDir)：异构条目逐个 GetPng，输出解析表（含耗时/缓存/失败原因）
//    ⚠ 条目口径见 BuildEntrySet 处注释（KI-068）：**21 行 = 8 类，但只有 13 个不同路径**。
//  · RunProbeShortcuts(outDir)：.lnk 解析表 + TargetExists 判定
//  · RunTestLaunch(n)：程序内 API 启动 n 次（不注入键鼠）+ 进程快照核对
//
// 条目集（验收 A7/A8）：exe / UWP(Store) / 文档 / 网络路径 / 坏链接 / 中文名 / emoji 名 / 超长名。
// 坏条目按 A7 降级记录，不崩；单条目解析耗时全部入证据。

#include <windows.h>
#include <shldisp.h>     // IShellItem/EHID 依赖前置（exdisp 需要 DISPIDs 类型）
#include <shlguid.h>     // BHID_EnumItems（ShlGuid.h）
#include <shlwapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "probe/Probes.h"
#include "shell/IconService.h"
#include "shell/LaunchService.h"
#include "shell/ShortcutService.h"

namespace mf {
namespace {

// ---- 条目集定义 ----
struct EntrySpec {
  std::wstring kind;    // 类型标签
  std::wstring path;    // 解析名（UWP 用 shell:AppsFolder\AUMID）
  std::wstring note;    // 备注（验收对照用）
};

// 20 个异构条目。构造/清理由 SetupEntrySet 负责（emoji/超长名/坏链接是临时生成的，真实存在的
// 系统 exe 直接引用）。UWP AUMID 首次运行时动态查询（见 ResolveUwpAumid）。
//
// ⚠ KI-091（2026-10-14，用户选定方案①）：`scratchDir` **必须是 %TEMP% 下的临时目录**，
//   不能再是 `outDir\entries`。原因（实测）：`.lnk` 由 `IPersistFile::Save` 每次运行重新生成，
//   二进制内部嵌有卷序列号/驱动器字符/时间戳 ⇒ **同一份"证据"每次跑都逐字节不同**
//   （23 字节差异全落在那些结构字段里），`git status` 每次 b2-selftest 后必然脏，
//   与批次计划 §D.1「证据必须可复现」直接冲突。
//   ⇒ 夹具（可随时重新生成）进 %TEMP%；evidence 只留**报告表**（b2-selftest 的断言读的是
//     报告表，不读 .lnk 二进制）—— 两者解耦后 evidence 才真正可复现。
//
// ⚠⚠ 第二个坑（当场踩到，同族第六次）：夹具挪走只是**一半**。报告表里打印的是**绝对路径**，
//   若目录名含 PID（第一版就是这么写的）⇒ 报告每次也不同 —— "把不可复现从 .lnk 搬进报告里"。
//   实测：`mf-probe-23176\中文条目.lnk` 每次运行 PID 都变。
//   ⇒ 目录名用**固定** `mf-probe-entries`（不含 PID），并且**写报告前把真实路径替换成
//     占位符 `<scratch>`**（见 ScrubPaths）—— 报告里不再出现任何进程相关字节。
//   并发安全：同一用户同时跑多个探针的概率极低；真撞车也只是后一个覆盖前一个的夹具
//   （夹具可随时重新生成、无状态），**不影响 evidence 的可复现性** —— 这是刻意的取舍。
constexpr const wchar_t* kScratchLeaf = L"mf-probe-entries";

// 前置声明：ScratchDirFor 要用 RemoveTree（定义在下方，见"第三个坑"注释）
void RemoveTree(const std::wstring& dir);

std::wstring ScratchDirFor() {
  wchar_t tmp[MAX_PATH]{};
  if (!GetTempPathW(MAX_PATH, tmp)) return L"";
  std::wstring dir = std::wstring(tmp) + kScratchLeaf;
  // 第三个坑的修法①：整目录删掉重建，保证不残留上一轮的旧缓存键产物
  RemoveTree(dir);
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

// 报告脱敏：把真实 scratch 路径换成占位符，使报告**逐字节可复现**（KI-091 同族第六次）。
std::wstring ScrubPaths(const std::wstring& text, const std::wstring& scratch) {
  if (scratch.empty()) return text;
  std::wstring out;
  out.reserve(text.size());
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t hit = text.find(scratch, pos);
    if (hit == std::wstring::npos) { out.append(text, pos, std::wstring::npos); break; }
    out.append(text, pos, hit - pos);
    out += L"<scratch>";
    pos = hit + scratch.size();
  }
  return out;
}

// ⚠⚠⚠ 第三个坑（实测抓到，同族第七次）——**方案① 的真正代价在这里**：
//   夹具 (.lnk) 每次运行由 `IPersistFile::Save` **重建** ⇒ **mtime 每次都变** ⇒
//   `IconService::CacheKey(path | dim | srcMtime | srcSize | lnkTargetMtime)` **键每次都变**
//   ⇒ 图标缓存里上一轮的 PNG **永不命中、也永不回收**，目录持续膨胀。
//   实测（同一输出目录连跑 `--probe-icons`）：第 1 遍 13 个 PNG → 第 3 遍 **18 个**，
//   且 `cacheSecondPass=18/21` 表面上"全命中"（那是**同一次运行内**第二遍读同一批 mtime 稳定的
//   真实系统条目；夹具类条目的旧键产物只是躺着不走）。
//   ⇒ 修法：**每次运行前把 scratch 目录整个删掉重建**，并在建完后把夹具的 mtime/size 固定下来。
//     仅删不固定 mtime 仍会变（重建时刻不同）；故两者都要做：
//       ① `RemoveDirectory` 递归删 → 保证不残留上一轮的旧键产物；
//       ② 建完后 `SetFileTime` 把每个夹具的写入时间钉到一个**常量**（kFixtureTime）
//          ⇒ 缓存键跨运行恒定 ⇒ 同一 outDir 反复跑不再增文件。
//   ⚠ 钉死 mtime 只用于**探针夹具**，绝不碰任何真实用户文件（夹具全在 %TEMP%\mf-probe-entries）。

// 递归删除目录（不引入 shlwapi 之外的依赖；顺序：先清空子项再删自身）
void RemoveTree(const std::wstring& dir) {
  if (dir.empty()) return;
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      const std::wstring name = fd.cFileName;
      if (name == L"." || name == L"..") continue;
      const std::wstring child = dir + L"\\" + name;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveTree(child);
      else {
        SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(child.c_str());
      }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryW(dir.c_str());
}

// 把"夹具文件的时间戳"钉成常量，使图标缓存键跨运行恒定（见上方第三个坑）
void PinFixtureTimestamps(const std::wstring& dir) {
  // 2000-01-01 00:00:00 UTC（常量，只要稳定即可；不用"当前时间"，否则键每次不同）
  SYSTEMTIME st{};
  st.wYear = 2000; st.wMonth = 1; st.wDay = 1;
  FILETIME ft{};
  if (!SystemTimeToFileTime(&st, &ft)) return;
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    const std::wstring name = fd.cFileName;
    if (name == L"." || name == L"..") continue;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    const std::wstring child = dir + L"\\" + name;
    HANDLE f = CreateFileW(child.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
      SetFileTime(f, &ft, &ft, &ft);
      CloseHandle(f);
    }
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}

std::vector<EntrySpec> BuildEntrySet(const std::wstring& scratchDir, std::wstring& uwpAumid) {
  // 1) 动态取一个 UWP AUMID（Store 应用在所有 Win11 上至少有 Store / Photos / Notepad）
  uwpAumid.clear();
  {
    // 用 PowerShell 不可行（要程序内）——直接枚举 AppsFolder shell 命名空间
    // CoInitialize 已在 main 完成（STA）
    // 走 SHGetKnownFolderPath 之外的轻量法：IShellItem AppsFolder 枚举
    IShellItem* apps = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, IID_PPV_ARGS(&apps))) && apps) {
      IEnumShellItems* en = nullptr;
      if (SUCCEEDED(apps->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&en))) && en) {
        IShellItem* it = nullptr;
        ULONG fetched = 0;
        while (uwpAumid.empty() && en->Next(1, &it, &fetched) == S_OK && fetched == 1) {
          PWSTR name = nullptr;
          if (SUCCEEDED(it->GetDisplayName(SIGDN_NORMALDISPLAY, &name))) {
            // 选一个明确的 Store 应用（避免拿到框架包）
            std::wstring disp = name;
            if (disp == L"Microsoft Store" || disp == L"记事本" || disp == L"Notepad") {
              PWSTR id = nullptr;
              if (SUCCEEDED(it->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &id))) {
                uwpAumid = id;
                CoTaskMemFree(id);
              }
            }
            CoTaskMemFree(name);
          }
          it->Release();
        }
        en->Release();
      }
      apps->Release();
    }
  }

  // 2) 生成临时条目：中文/emoji/超长名/坏链接/文档
  CreateDirectoryW(scratchDir.c_str(), nullptr);
  std::wstring doc = scratchDir + L"\\readme.txt";
  { HANDLE h = CreateFileW(doc.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, "macfolder probe\n", 16, &w, nullptr); CloseHandle(h); } }

  std::wstring cn   = scratchDir + L"\\中文条目.lnk";
  std::wstring emoji= scratchDir + L"\\📌标注条目.lnk";
  std::wstring longName = scratchDir + L"\\" + std::wstring(100, L'长') + L".lnk";
  // 条目名"本身"超长（A8 语义），但整路径需留在 MAX_PATH 内——220 个汉字 × 3 字节 = 660 B，
  // 加上 evidence 深目录必然超 260，实测 0x80070002。100 字符（300 B）+ 本机路径 ≈ 240 B，可行。
  // 上面注释里的旧值保留作教训：条目集设计要把"目录深度 + 文件名"一起算进 MAX_PATH。
  std::wstring badLnk = scratchDir + L"\\broken.lnk";

  // 用 IShellLink 造 4 个真 lnk（指向 notepad），坏 lnk 指向不存在的路径
  auto MakeLnk = [&](const std::wstring& lnk, const std::wstring& tgt, const std::wstring& args) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl))) || !sl) return;
    IPersistFile* pf = nullptr;
    sl->SetPath(tgt.c_str());
    sl->SetArguments(args.c_str());
    sl->SetWorkingDirectory(scratchDir.c_str());
    sl->SetDescription(L"MacFolder probe entry");
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && pf) {
      pf->Save(lnk.c_str(), TRUE);
      pf->Release();
    }
    sl->Release();
  };
  MakeLnk(cn,    L"C:\\Windows\\System32\\notepad.exe", doc);
  MakeLnk(emoji, L"C:\\Windows\\System32\\notepad.exe", doc);
  MakeLnk(longName, L"C:\\Windows\\System32\\notepad.exe", doc);
  MakeLnk(badLnk, scratchDir + L"\\no_such_target.exe", L"");

  // **无目标** lnk（KI-067 的回归夹具）：不设 path 就保存 → GetPath 返回空。
  // 它模拟 PIDL-only 类目标（控制面板项 / shell:AppsFolder / URL 快捷方式）的
  // "链接有效但没有文件路径"这一情形 —— 必须**不得**被判成失效。
  std::wstring noTargetLnk = scratchDir + L"\\notarget.lnk";
  {
    IShellLinkW* sl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl))) && sl) {
      IPersistFile* pf = nullptr;
      sl->SetDescription(L"MacFolder probe: no-target link");
      if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && pf) {
        pf->Save(noTargetLnk.c_str(), TRUE);
        pf->Release();
      }
      sl->Release();
    }
  }

  std::vector<EntrySpec> v;
  auto push = [&](const wchar_t* kind, const std::wstring& p, const wchar_t* note) {
    v.push_back({kind, p, note});
  };

  // 8 类异构条目（A7/A8），共 21 行：真实系统 exe ×5 + UWP ×3 + 文档 ×3 + 网络路径 ×2 +
  // 坏链接 ×3 + 中文 ×1 + emoji ×1 + 超长名 ×2
  // ⚠ KI-068 口径澄清（2026-10-14）：**21 行 ≠ 21 个不同路径** —— 其中
  //   UWP ×3 / 文档 ×3 / 坏链接 ×3 / 超长名 ×2 是**同一路径的重复行**（循环 push），
  //   唯一不同路径实际是 **13 个**。重复行的作用只是额外覆盖"二遍缓存命中"，
  //   故报告与自检**不得**把"21 条"读成"21 个不同条目"。**8 类覆盖仍然成立。**
  push(L"exe",   L"C:\\Windows\\System32\\notepad.exe",        L"系统自带");
  push(L"exe",   L"C:\\Windows\\System32\\dxdiag.exe",         L"系统自带（mspaint 在 Win11 24H2 已移除，2026-10-12 实测）");
  push(L"exe",   L"C:\\Windows\\System32\\cmd.exe",            L"系统自带");
  push(L"exe",   L"C:\\Windows\\regedit.exe",                  L"需要提升");
  push(L"exe",   L"C:\\Windows\\System32\\charmap.exe",        L"系统自带");
  if (!uwpAumid.empty()) {
    // GetImage 的解析名必须带 shell:AppsFolder\ 前缀（裸 AUMID 实测 0x80070002）
    for (int i = 0; i < 3; ++i) push(L"uwp", L"shell:AppsFolder\\" + uwpAumid, L"shell:AppsFolder AUMID（重复行·测二遍缓存）");
  } else {
    Log::Warn(L"probe-icons: 未找到 UWP AUMID（3 条 UWP 记为 SKIP，不虚构）");
  }
  for (int i = 0; i < 3; ++i) push(L"doc", doc, L"文本文档（重复行·测二遍缓存）");
  push(L"net",   L"\\\\localhost\\c$\\Windows\\System32\\notepad.exe", L"UNC 路径（本机管理共享）");
  push(L"net",   L"\\\\localhost\\c$\\Windows\\regedit.exe",           L"UNC 路径");
  for (int i = 0; i < 3; ++i) push(L"bad", scratchDir + L"\\no_such_target.exe", L"坏路径（A7）（重复行）");
  push(L"lnk-cn",   cn,      L"中文名条目（A8）");
  push(L"lnk-emoji",emoji,   L"emoji 名条目（A8）");
  for (int i = 0; i < 2; ++i) push(L"lnk-long", longName, L"超长名条目（A8）（重复行·测二遍缓存）");
  push(L"lnk-bad",  badLnk,  L"坏链接 lnk（A7：目标不存在）");
  return v;
}

// 写表：icons 结果 → outDir\icons-report.txt；shortcuts → shortcuts-report.txt
//
// ⚠ 2026-10-14 修复（B4i 复检连带发现，与 KI-091 同轮）：此前 `RunProbeShortcuts` **只创建
//   `outDir\entries`、从不创建 `outDir` 本身** ⇒ 传一个尚不存在的目录时，报告写在
//   "不存在的目录"里必然失败，而探针仍返回 0（口径：跑完即 0，结论看表）——
//   于是"报告没写出来"伪装成"跑完了"。实测：`--probe-shortcuts=build\bin\shortcuts-out`
//   （该目录此前不存在）→ `[ERR] 写报告失败` + `parsedOk=0`，而 `b2-selftest` 传的是
//   已存在的 evidence 目录，所以这条路径从未被门禁碰到。修法：写报告前确保目录存在。
void EnsureDir(const std::wstring& dir) {
  if (dir.empty()) return;
  // 逐级创建（与 IconService 同法：不引入 SHCreateDirectoryEx 的额外依赖顺序问题）
  std::wstring acc;
  for (size_t i = 0; i < dir.size(); ++i) {
    acc.push_back(dir[i]);
    if (dir[i] == L'\\' && i > 2) CreateDirectoryW(acc.c_str(), nullptr);
  }
  CreateDirectoryW(dir.c_str(), nullptr);
}

void WriteReport(const std::wstring& path, const std::wstring& content) {
  const size_t slash = path.find_last_of(L"\\/");
  if (slash != std::wstring::npos) EnsureDir(path.substr(0, slash));
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) { Log::Error(L"写报告失败: " + path); return; }
  std::string u8 = Narrow(content);
  DWORD w = 0;
  WriteFile(h, u8.data(), (DWORD)u8.size(), &w, nullptr);
  CloseHandle(h);
}

}  // namespace

// ---- probe-icons ----
int RunProbeIcons(const std::wstring& outDir) {
  Log::Info(L"probe-icons 开始，输出目录: " + outDir);
  std::wstring cacheDir = outDir + L"\\icon-cache";
  IconService svc(cacheDir);

  std::wstring scratch = ScratchDirFor();   // KI-091：夹具进 %TEMP%，不进 evidence
  std::wstring uwp;
  auto entries = BuildEntrySet(scratch, uwp);
  PinFixtureTimestamps(scratch);   // 第三个坑的修法②：钉死夹具 mtime ⇒ 缓存键跨运行恒定

  int okCount = 0, badCount = 0, skipCount = 0;
  double totalMs = 0.0, worst = 0.0;
  std::wstring worstPath;
  std::wstring table =
      L"# B2 probe-icons 解析表\n# kind | dim | ok | fromCache | ms | hr | note | path\n";

  // KI-068 口径自证：报告里**直接打印**"行数 / 不同路径数"，让读者不必去数。
  //   为什么要有这一行：此前"20 异构条目"的写法容易被读成"20 个不同条目"，
  //   而实际存在重复行（循环 push 的 uwp/doc/bad/lnk-long）。数字自己说话，不靠注释约定。
  {
    std::vector<std::wstring> uniq;
    for (const auto& e : entries) {
      bool seen = false;
      for (const auto& u : uniq) { if (u == e.path) { seen = true; break; } }
      if (!seen) uniq.push_back(e.path);
    }
    wchar_t head[256];
    swprintf_s(head, L"# 条目口径（KI-068）：%zu 行 / %zu 个不同路径（重复行用于覆盖二遍缓存）\n",
               entries.size(), uniq.size());
    table += head;
    Log::Info(std::wstring(L"probe-icons: 条目口径 ") + std::to_wstring(entries.size()) + L" 行 / " +
              std::to_wstring(uniq.size()) + L" 个不同路径");
  }

  for (auto& e : entries) {
    int dim = 96;
    IconResult r = svc.GetPng(e.path, dim);
    totalMs += r.ms;
    if (r.ok) { ++okCount; } else { ++badCount; }   // 失败一律计 bad（skip 只用于"环境里根本不存在该类条目"）
    if (r.ms > worst) { worst = r.ms; worstPath = e.path; }
    wchar_t line[1024];
    swprintf_s(line, L"%s\t%d\t%d\t%d\t%.2f\t0x%08X\t%s\t%s\n",
               e.kind.c_str(), dim, r.ok ? 1 : 0, r.fromCache ? 1 : 0,
               r.ms, (unsigned)r.hr, e.note.c_str(), e.path.c_str());
    table += line;
    Log::Info(std::wstring(L"probe-icons: ") + (r.ok ? L"OK  " : L"FAIL") + L" " + e.kind + L" " +
              e.path + L" (" + std::to_wstring((int)r.ms) + L" ms)");
  }

  // 缓存命中验证：第二遍应全部 fromCache
  int hitCount = 0;
  for (auto& e : entries) {
    IconResult r2 = svc.GetPng(e.path, 96);
    if (r2.ok && r2.fromCache) ++hitCount;
  }

  table += L"\n# 汇总\n";
  table += L"total=" + std::to_wstring(entries.size()) +
           L" ok=" + std::to_wstring(okCount) +
           L" bad=" + std::to_wstring(badCount) +
           L" skip=" + std::to_wstring(skipCount) + L"\n";
  table += L"cacheSecondPass=" + std::to_wstring(hitCount) + L"/" + std::to_wstring(entries.size()) + L"\n";
  table += L"totalMs=" + std::to_wstring((int)totalMs) +
           L" worstMs=" + std::to_wstring((int)worst) + L" worstPath=" + worstPath + L"\n";

  WriteReport(outDir + L"\\icons-report.txt", ScrubPaths(table, scratch));
  Log::Info(L"probe-icons 完成 ok=" + std::to_wstring(okCount) + L" bad=" + std::to_wstring(badCount) +
            L" cache2nd=" + std::to_wstring(hitCount));
  return 0;   // 探针口径：跑完即 0，结论看表
}

// ---- probe-shortcuts ----
int RunProbeShortcuts(const std::wstring& outDir) {
  Log::Info(L"probe-shortcuts 开始");
  ShortcutService svc;
  std::wstring scratch = ScratchDirFor();   // KI-091：夹具进 %TEMP%，不进 evidence
  std::wstring uwp;
  auto entries = BuildEntrySet(scratch, uwp);
  PinFixtureTimestamps(scratch);   // 第三个坑的修法②：钉死夹具 mtime ⇒ 缓存键跨运行恒定
  // KI-067 回归夹具：**无目标**链接（文件由 BuildEntrySet 一并生成）。
  // 只加进本探针（不加进 icons 条目集，避免改动 A7/A8 那 21 行的既有口径）。
  entries.push_back({L"lnk-notarget", scratch + L"\\notarget.lnk",
                     L"无目标链接（KI-067：无路径≠失效）"});

  // 列口径（KI-067 后）：hasPath/exists/missing/shellResolvable 四列替代原来的单个 targetExists ——
  // 因为"有没有路径"与"失没失效"是**两件事**，混成一列正是漏判的根源。
  std::wstring table =
      L"# B2 probe-shortcuts 解析表\n# path | ok | hasPath | exists | missing | shellResolvable | ms | target | args | workDir | desc\n";
  int lnkCount = 0, parsedOk = 0, missingCount = 0, noPathCount = 0;
  for (auto& e : entries) {
    if (e.kind.rfind(L"lnk-", 0) != 0) continue;
    ++lnkCount;
    ShortcutInfo i = svc.Parse(e.path);
    if (i.ok) ++parsedOk;
    TargetCheck tc = svc.CheckTarget(i);
    const bool missing = (tc.verdict == TargetVerdict::TargetMissing);
    if (missing) ++missingCount;
    if (tc.verdict == TargetVerdict::NoPathUnknown) ++noPathCount;
    wchar_t line[2048];
    swprintf_s(line, L"%s\t%d\t%d\t%d\t%d\t%d\t%.2f\t%s\t%s\t%s\t%s\n",
               e.path.c_str(), i.ok ? 1 : 0, tc.hasPath ? 1 : 0, tc.exists ? 1 : 0,
               missing ? 1 : 0, tc.shellResolvable ? 1 : 0, i.ms,
               i.target.c_str(), i.args.c_str(), i.workDir.c_str(), i.desc.c_str());
    table += line;
  }
  table += L"\nlnkTotal=" + std::to_wstring(lnkCount) + L" parsedOk=" + std::to_wstring(parsedOk) +
           L" missing=" + std::to_wstring(missingCount) +
           L" noPathUnknown=" + std::to_wstring(noPathCount) + L"\n";
  WriteReport(outDir + L"\\shortcuts-report.txt", ScrubPaths(table, scratch));
  Log::Info(L"probe-shortcuts 完成 lnk=" + std::to_wstring(lnkCount) +
            L" parsedOk=" + std::to_wstring(parsedOk) + L" missing=" + std::to_wstring(missingCount) +
            L" noPathUnknown=" + std::to_wstring(noPathCount));
  return 0;
}

// ---- test-launch ----
namespace {

// 进程快照：按 pid 存活判定（不注入任何输入）
bool ProcessAlive(DWORD pid) {
  if (pid == 0) return false;
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return false;
  DWORD code = 0;
  BOOL got = GetExitCodeProcess(h, &code);
  CloseHandle(h);
  return got && code == STILL_ACTIVE;
}

}  // namespace

int RunTestLaunch(int count) {
  if (count <= 0) count = 100;
  Log::Info(L"test-launch 开始，次数=" + std::to_wstring(count));
  std::wstring target = L"C:\\Windows\\System32\\cmd.exe";
  std::wstring args = L"/c exit";   // 启动后立即退出，避免堆 100 个进程

  int okCount = 0, failCount = 0, pidSeen = 0;
  double totalMs = 0.0, worst = 0.0;
  std::vector<DWORD> pids;
  std::vector<HANDLE> pending;   // 当前批未等句柄
  std::vector<HANDLE> handles;   // 保留句柄：等"本进程"退出，杜绝 PID 复用假阳性
  auto DrainBatch = [&](int batchMs = 10000) {
    for (int waited = 0; waited < batchMs; waited += 50) {
      int alive = 0;
      for (HANDLE h : pending) {
        if (h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT) ++alive;
      }
      if (alive == 0) break;
      Sleep(50);
    }
    for (HANDLE h : pending) {
      if (h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT) handles.push_back(h);  // 超时留档
      else if (h) CloseHandle(h);
    }
    pending.clear();
  };
  // ⚠ 实测教训：100 连发不等待 → cmd 窗口级联堆积 → 后续启动整体变慢 → 10s 全超时。
  //   改为每 10 个一批，等本批全部退出再启动下批（批内等待上限 10s）。
  for (int i = 0; i < count; ++i) {
    LaunchResult r = LaunchService::Launch(target, args, L"", false);
    totalMs += r.ms;
    if (r.ms > worst) worst = r.ms;
    if (r.ok) {
      ++okCount;
      if (r.pid) { ++pidSeen; pids.push_back(r.pid); }
      if (r.process) { pending.push_back(r.process); }
    } else {
      ++failCount;
      Log::Warn(L"test-launch 第 " + std::to_wstring(i + 1) + L" 次失败: " + r.failureHint);
    }
    if ((i + 1) % 10 == 0) DrainBatch();
  }
  DrainBatch();   // 收尾批
  // 宽限轮：连续 3 轮 100 次启动（selftest 场景）后系统负载会让个别批 10s 不够，
  // 实测 handleTimeoutLeft=10 的"假残留"。超时句柄统一再给 30s；仍超时才算真残留。
  if (!handles.empty()) {
    for (int waited = 0; waited < 30000; waited += 100) {
      int alive = 0;
      for (HANDLE h : handles) if (h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT) ++alive;
      if (alive == 0) break;
      Sleep(100);
    }
    std::vector<HANDLE> still;
    for (HANDLE h : handles) {
      if (h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT) still.push_back(h);
      else if (h) CloseHandle(h);
    }
    handles.swap(still);
  }

  // 全部句柄此时已处理；handles 只剩 10s 内仍未退出的"真残留"
  bool allExited = handles.empty();
  int handleTimeoutLeft = (int)handles.size();
  for (HANDLE h : handles) if (h) CloseHandle(h);
  handles.clear();
  Sleep(300);   // 退出码写入与句柄清理的收尾余量

  // 残留判定 = 句柄级：allExited（分批 10s 内全部退出）且无超时残留。
  // PID 快照只作诊断输出——它会撞 PID 复用假阳性（实测 90~100 全是噪声），不进判定。
  int pidSnapshotNoise = 0;
  for (DWORD p : pids) if (ProcessAlive(p)) ++pidSnapshotNoise;

  // 失败分支验证（A7）：真机只跑"坏目标"这一条真实失败证据。
  //
  // ⚠ B2′ 复检（KI-065）全过程，值得留档：
  //   ① 原实现用 `C:\Windows\System32\readme.txt` 当"无关联"用例 —— 该文件**并不存在**，
  //      于是它与"坏目标"走的是**同一条** ERROR_FILE_NOT_FOUND，日志却把两条分别命名
  //      （"永远通过的夹具"同族：看起来覆盖了两个分支，实际只覆盖一个）。
  //   ② 第一版修法：在 %TEMP% 造一个真·无关联扩展名的文件再启动它。**实测更糟** ——
  //      这台机器上 ShellExecuteEx 对未知扩展名**返回成功**（外壳接管，err=0，分支根本没走到），
  //      并且在 `HKCU\...\Explorer\FileExts\.<ext>` 留下 OpenWithList 记录（**污染用户注册表**）。
  //      该键已清理，夹具已废。
  //   ③ 最终修法：真机不再制造无关联场景；映射本身（纯函数）改为**直接单元断言**，
  //      既能证明 `ERROR_NO_ASSOCIATION` 有正确文案，又零副作用、零 UI。
  LaunchResult bad = LaunchService::Launch(L"C:\\no\\such\\target.exe", L"", L"", false);

  // 映射单元断言：每条的期望文案是**契约**（设计-v4 §7.4 的失败分支），必须逐字相等
  struct HintCase { DWORD err; const wchar_t* expect; };
  const HintCase hintCases[] = {
      {ERROR_FILE_NOT_FOUND, L"目标不存在或已被移动"},
      {ERROR_PATH_NOT_FOUND, L"路径不存在"},
      {ERROR_ACCESS_DENIED, L"没有权限执行该目标"},
      {ERROR_CANCELLED, L"已取消（用户拒绝了管理员授权）"},
      {ERROR_NO_ASSOCIATION, L"该文件类型没有关联的打开方式"},
      {ERROR_SHARING_VIOLATION, L"目标正被占用"},
  };
  int hintFail = 0;
  for (const auto& h : hintCases) {
    if (LaunchService::HintForError(h.err) != h.expect) {
      ++hintFail;
      Log::Error(L"test-launch: 失败分支文案不符 err=" + std::to_wstring(h.err) + L" 实测=" +
                 LaunchService::HintForError(h.err) + L" 期望=" + h.expect);
    }
  }
  // 未知错误码必须回落到"带错误码的通用文案"（不得空串）
  if (LaunchService::HintForError(0xDEADBEEFu).empty()) ++hintFail;

  Log::Info(L"test-launch 完成 ok=" + std::to_wstring(okCount) + L"/" + std::to_wstring(count) +
            L" 失败=" + std::to_wstring(failCount) +
            L" allExited=" + std::to_wstring(allExited ? 1 : 0) +
            L" handleTimeoutLeft=" + std::to_wstring(handleTimeoutLeft) +
            L" pidSnapshotNoise=" + std::to_wstring(pidSnapshotNoise) +
            L" 坏目标失败分支=" + bad.failureHint + L"(err=" + std::to_wstring(bad.lastError) + L")" +
            L" 失败映射单元断言=" + (hintFail == 0 ? L"6+1 全通过" : (std::to_wstring(hintFail) + L" 项失败")));
  // 验收：100/100 成功 + 句柄级等待后无残留 + 坏目标确实走了失败分支 + 失败映射逐条正确 → 0，否则 2
  if (okCount == count && allExited && handleTimeoutLeft == 0 && !bad.ok && hintFail == 0) return 0;
  return 2;
}

}  // namespace mf
