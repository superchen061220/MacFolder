#include "common/Log.h"

#include <windows.h>
#include <shlobj_core.h>   // SHCreateDirectoryExW

#include <cstdio>
#include <ctime>
#include <mutex>

namespace mf {
namespace {

std::mutex g_mu;
FILE* g_file = nullptr;
bool g_ownFile = false;
std::wstring g_path;   // 当前日志文件全路径（B6 门禁断言"原值已记录"要用）

const wchar_t* LevelTag(LogLevel lvl) {
  switch (lvl) {
    case LogLevel::Debug: return L"DBG";
    case LogLevel::Info:  return L"INF";
    case LogLevel::Warn:  return L"WRN";
    case LogLevel::Error: return L"ERR";
  }
  return L"???";
}

std::wstring NowStamp() {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, L"%04d-%02d-%02d %02d:%02d:%02d.%03d",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
  return buf;
}

std::wstring TodayName() {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, L"%04d%02d%02d", st.wYear, st.wMonth, st.wDay);
  return buf;
}

}  // namespace

LogConfig Log::cfg_;
bool Log::inited_ = false;

void Log::Init(const LogConfig& cfg) {
  std::lock_guard lk(g_mu);
  cfg_ = cfg;
  inited_ = true;
  EnsureFile();
}

void Log::Shutdown() {
  std::lock_guard lk(g_mu);
  if (g_file && g_ownFile) {
    fclose(g_file);
    g_file = nullptr;
    g_ownFile = false;
  }
  inited_ = false;
}

void Log::Write(LogLevel lvl, std::wstring_view msg) {
  if (!inited_) return;
  if (static_cast<int>(lvl) < static_cast<int>(cfg_.minLevel)) return;

  std::lock_guard lk(g_mu);
  std::wstring line = NowStamp() + L" [" + LevelTag(lvl) + L"] " + std::wstring(msg) + L"\n";

  if (cfg_.alsoStdout) {
    // 关键：被重定向到文件/管道时 WriteConsoleW 静默失败（无控制台）。
    // 必须先取句柄类型再决定写法，否则 --probe-* 的 stdout 会是空的（B1 实测踩过）。
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD kind = h ? GetFileType(h) : FILE_TYPE_UNKNOWN;
    if (h && h != INVALID_HANDLE_VALUE && kind == FILE_TYPE_CHAR) {
      // 真控制台：宽字符直写，不受 ACP 影响
      DWORD written = 0;
      WriteConsoleW(h, line.c_str(), (DWORD)line.size(), &written, nullptr);
    } else if (h && h != INVALID_HANDLE_VALUE) {
      // 重定向：写 UTF-16LE 字节（本机 ACP=936 下若按窄字符写会被 GBK 化）
      DWORD written = 0;
      WriteFile(h, line.data(), (DWORD)(line.size() * sizeof(wchar_t)), &written, nullptr);
      FlushFileBuffers(h);
    }
    // 调试器始终可见（OutputDebugStringW 用宽字符）
    OutputDebugStringW(line.c_str());
  }

  if (g_file) {
    // ⚠ B2′（2026-10-12 实测缺陷）：此前直接 fwrite wchar_t 宽字节，日志文件实际是
    //   UTF-16LE 无 BOM——违反"给机器消费的文件一律 UTF-8 无 BOM"契约（Format-Hex 实证
    //   `32 00 30 00 …`），且无 BOM 时连 PS7 都读不出（AGENTS.md 编码协议第 4 条）。
    //   改为按 UTF-8 窄字节落盘；逐条转，不在启动时做全局编码切换。
    std::string u8 = Narrow(line);
    fwrite(u8.data(), 1, u8.size(), g_file);
    fflush(g_file);
  }
}

std::wstring Log::Hr(HRESULT hr) {
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, L"0x%08X", (unsigned)hr);
  std::wstring s = buf;
  // 常见 facility 码的可读名（不追求完备，够排障即可）
  if (HRESULT_FACILITY(hr) == FACILITY_WIN32) {
    s += L" (win32 " + std::to_wstring(HRESULT_CODE(hr)) + L")";
  }
  return s;
}

void Log::EnsureFile() {
  if (g_file || cfg_.dir.empty()) return;
  // 目录创建：SHCreateDirectoryExW 需要 shell32（已链接）；它接受完整路径
  HRESULT hr = SHCreateDirectoryExW(nullptr, cfg_.dir.c_str(), nullptr);
  if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) return;

  // 追加写，按 UTF-8 窄字节落盘（Write 里已转）。
  // ⚠ B2′ 实测缺陷：当日志文件里残留旧版写入的 UTF-16LE 内容时，追加 UTF-8 会变成
  //   "半 UTF-16 半 UTF-8"的混合文件。检测：首两字节呈 UTF-16LE 字节模式（第 2 字节为 0）
  //   且今天还没写过 → 换新文件名 -u8 后缀，不覆写旧文件、不再往里追加。
  std::wstring path = cfg_.dir;
  if (path.back() != L'\\') path += L'\\';
  path += (cfg_.prefix.empty() ? L"MacFolder" : cfg_.prefix) + L"-" + TodayName() + L".log";
  {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 0) {
      HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, 0, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        unsigned char head[4] = {0, 0, 0, 0};
        DWORD rd = 0;
        ReadFile(h, head, 4, &rd, nullptr);
        CloseHandle(h);
        bool oldWasUtf16 = (head[1] == 0 && head[0] != 0);   // UTF-16LE ASCII 段特征
        if (oldWasUtf16) {
          path = cfg_.dir + L"\\" + (cfg_.prefix.empty() ? L"MacFolder" : cfg_.prefix) +
                 L"-" + TodayName() + L"-u8.log";
        }
      }
    }
  }
  g_file = _wfsopen(path.c_str(), L"ab", _SH_DENYWR);
  // ---- 2026-10-24（B7b-1）：主日志被别的实例独占时的兜底 ----
  //   背景：产品实例用 `_SH_DENYWR` 打开当日日志 ⇒ 同一时刻任何**第二个**进程
  //   （包括所有 `--test-*` 门禁）都打不开它。过去的表现是**静默关掉日志**，
  //   于是"日志里必须有某条记录"这类断言全部报红 —— 而门禁看起来像代码坏了。
  //   实测代价：本轮 `--test-config` 红了 4 条，全部是"日志内容"类，逻辑断言全过。
  //   做法：换一个带 pid 的文件名重试（进程间互不干扰），并把 g_path 指过去，
  //   这样 `Log::CurrentPath()`（门禁断言读的就是它）拿到的是**本进程自己的**那份。
  if (!g_file) {
    const std::wstring alt = cfg_.dir + L"\\" + (cfg_.prefix.empty() ? L"MacFolder" : cfg_.prefix) +
                             L"-" + TodayName() + L"-p" + std::to_wstring(GetCurrentProcessId()) +
                             L".log";
    g_file = _wfsopen(alt.c_str(), L"ab", _SH_DENYWR);
    if (g_file) path = alt;
  }
  g_ownFile = (g_file != nullptr);
  g_path = g_ownFile ? path : std::wstring();
}

std::wstring Log::CurrentPath() {
  std::lock_guard lk(g_mu);
  return g_path;
}

std::wstring Widen(std::string_view s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  if (n <= 0) {
    // 不是合法 UTF-8：逐字节转，不抛
    std::wstring out;
    out.reserve(s.size());
    for (char c : s) out.push_back((wchar_t)(unsigned char)c);
    return out;
  }
  std::wstring out((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
  return out;
}

std::string Narrow(std::wstring_view s) {
  if (s.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string out((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
  return out;
}

}  // namespace mf
