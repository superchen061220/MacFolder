#pragma once
// MacFolder · common/Log.h
// B1 范围：文件 + 控制台双路日志，UTF-8 无 BOM，按天轮转（单文件，够 B1–B8 用）。
// 为什么自研：设计-v4 §8「零第三方依赖」。

#include <string>
#include <string_view>
#include <vector>

#include <windows.h>   // HRESULT

namespace mf {

enum class LogLevel { Debug, Info, Warn, Error };

struct LogConfig {
  std::wstring dir;      // 日志目录；为空则只写控制台
  std::wstring prefix;   // 文件名前缀，默认 L"MacFolder"
  LogLevel minLevel = LogLevel::Debug;
  bool alsoStdout = true;
};

class Log {
 public:
  static void Init(const LogConfig& cfg);
  static void Shutdown();

  static void Write(LogLevel lvl, std::wstring_view msg);
  static void Debug(std::wstring_view msg) { Write(LogLevel::Debug, msg); }
  static void Info(std::wstring_view msg) { Write(LogLevel::Info, msg); }
  static void Warn(std::wstring_view msg) { Write(LogLevel::Warn, msg); }
  static void Error(std::wstring_view msg) { Write(LogLevel::Error, msg); }

  // 便捷：HRESULT → "0x80070057 (E_INVALIDARG)" 形式的可读串
  static std::wstring Hr(HRESULT hr);

 private:
  static void EnsureFile();
  static LogConfig cfg_;
  static bool inited_;
};

// 窄串 → 宽串（UTF-8 假定），失败时逐字节转，不抛
std::wstring Widen(std::string_view s);
std::string Narrow(std::wstring_view s);

}  // namespace mf
