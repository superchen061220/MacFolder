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
    fwrite(line.data(), sizeof(wchar_t), line.size(), g_file);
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

  std::wstring path = cfg_.dir;
  if (path.back() != L'\\') path += L'\\';
  path += (cfg_.prefix.empty() ? L"MacFolder" : cfg_.prefix) + L"-" + TodayName() + L".log";

  // 追加写；UTF-16LE 由 fwrite(wchar_t) 天然保证，读取方需知情
  g_file = _wfsopen(path.c_str(), L"ab", _SH_DENYWR);
  g_ownFile = (g_file != nullptr);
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
