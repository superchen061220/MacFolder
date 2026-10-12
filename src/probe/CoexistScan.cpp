#include "probe/CoexistScan.h"

#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <map>

#include "common/Log.h"
#include "common/Util.h"

#pragma comment(lib, "psapi.lib")

namespace mf {
namespace {

// ---- 已知同类桌面工具表（出处见每条 why）----
// 来源：设计-v4 §F.3 风险表与 §10 开源项目调研、known-issues KI-019（本机 DeskBox 残留自启项）。
// 说明：这是**线索表**不是黑名单 —— 命中只表示"环境里有这类软件"，
//       不代表冲突已发生（是否真的抢 Z 序要 B4 实测）。
struct KnownTool {
  const wchar_t* exe;   // 不含 .exe，比较时忽略大小写
  const wchar_t* why;
};

const KnownTool kKnown[] = {
    {L"nexus", L"Winstep Nexus：桌面 dock，设计-v4 §F.3 点名"},
    {L"nexusdock", L"Winstep Nexus 变体：设计-v4 §F.3 点名"},
    {L"deskbox", L"DeskBox：同类桌面整理器，本机有残留配置与失效自启项（KI-019）"},
    {L"mumu", L"MuMu 模拟器：设计-v4 §F.3 点名"},
    {L"mumuplyer", L"MuMu Player：设计-v4 §F.3 点名"},
    {L"losslessscaling", L"Lossless Scaling：设计-v4 §F.3 点名（全屏覆盖类）"},
    {L"rainmeter", L"Rainmeter：桌面层 Widget 工具，同类 Z 序竞争者"},
    {L"wallpaper32", L"Wallpaper Engine（32 位）：接管 WorkerW 桌面层"},
    {L"wallpaper64", L"Wallpaper Engine（64 位）：接管 WorkerW 桌面层"},
    {L"livelywpf", L"Lively Wallpaper：动态壁纸，接管 WorkerW 桌面层"},
    {L"lively", L"Lively Wallpaper 变体"},
    {L"translucenttb", L"TranslucentTB：任务栏透明化，常与桌面层工具同装"},
    {L"nvdock", L"NvDock：桌面 dock"},
    {L"rocketdock", L"RocketDock：桌面 dock"},
    {L"stardock", L"Stardock 系（Fences/ObjectDock）：桌面整理"},
    {L"fences", L"Stardock Fences：桌面整理器"},
    {L"coodesker", L"Coodesker：桌面整理器"},
    {L"maye", L"Maye Lite：快捷启动工具"},
    {L"lucy", L"Lucy 快速启动：同类启动器"},
};

std::wstring Lower(std::wstring_view s) {
  std::wstring o(s);
  std::transform(o.begin(), o.end(), o.begin(),
                 [](wchar_t c) { return (wchar_t)towlower(c); });
  return o;
}

// 取进程映像名（不含路径）；失败返回空串。**只读**。
std::wstring ProcImageName(DWORD pid) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return {};
  wchar_t path[MAX_PATH]{};
  DWORD n = MAX_PATH;
  std::wstring name;
  if (QueryFullProcessImageNameW(h, 0, path, &n)) {
    std::wstring full = path;
    size_t slash = full.find_last_of(L"\\/");
    name = (slash == std::wstring::npos) ? full : full.substr(slash + 1);
  }
  CloseHandle(h);
  return name;
}

struct WorkerEnumCtx {
  std::map<DWORD, int>* counts = nullptr;
};

BOOL CALLBACK CountWorkerWProc(HWND hwnd, LPARAM lp) {
  auto* ctx = reinterpret_cast<WorkerEnumCtx*>(lp);
  wchar_t cls[64]{};
  GetClassNameW(hwnd, cls, 64);
  if (wcscmp(cls, L"WorkerW") == 0) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid) (*ctx->counts)[pid]++;
  }
  return TRUE;
}

}  // namespace

CoexistReport ScanCoexistTools() {
  CoexistReport rep;

  // ---- ① 进程快照（只读）----
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) {
    mf::Log::Warn(std::wstring(L"CoexistScan: 进程快照失败 ") + mf::LastErrorText());
    return rep;
  }

  PROCESSENTRY32W pe{};
  pe.dwSize = sizeof(pe);
  if (Process32FirstW(snap, &pe)) {
    do {
      ++rep.procsScanned;
      std::wstring exe = pe.szExeFile;
      std::wstring low = Lower(exe);
      // 去掉 .exe 便于与表比较
      std::wstring stem = low;
      if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, L".exe") == 0) {
        stem = stem.substr(0, stem.size() - 4);
      }
      for (const auto& k : kKnown) {
        if (stem == k.exe) {
          rep.tools.push_back(CoexistTool{exe, pe.th32ProcessID, k.why});
          break;
        }
      }
    } while (Process32NextW(snap, &pe));
  }
  CloseHandle(snap);

  // ---- ② 拥有 WorkerW 的非 explorer 进程（经验判据）----
  std::map<DWORD, int> counts;
  WorkerEnumCtx ctx{&counts};
  EnumWindows(CountWorkerWProc, reinterpret_cast<LPARAM>(&ctx));

  for (auto& [pid, n] : counts) {
    rep.workerWsSeen += n;
    std::wstring exe = ProcImageName(pid);
    if (exe.empty()) exe = L"(无法读取映像名)";
    if (Lower(exe) == L"explorer.exe") continue;   // explorer 是正常宿主
    rep.workerOwners.push_back(WorkerOwner{exe, pid, n});
  }
  std::sort(rep.workerOwners.begin(), rep.workerOwners.end(),
            [](const WorkerOwner& a, const WorkerOwner& b) { return a.workerCount > b.workerCount; });

  return rep;
}

}  // namespace mf
