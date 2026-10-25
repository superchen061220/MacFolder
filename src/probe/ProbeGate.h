#pragma once
// MacFolder · probe/ProbeGate.h
// 判定表公共装置（2026-10-25 项目整理轮）。
//
// 背景：B4–B7b 的 8 支探针各自复制了同一套 g_checks / g_bad / g_table +
//   Row / Check / WriteReport（40-token 窗口扫描实测：`Check` 10 处定义、
//   `WriteReport` 6 处，约 350–400 行重复），且两版的写盘校验不一致
//   （一版只看 WriteFile 返回值，另一版还要求 written == size）。
//   这里把计数、排版、日志、UTF-8 落盘收成一处，探针只保留自己的断言内容。
//
// 兼容口径（**输出逐字节不变**）：
//   · DetailStyle::Padded  —— 判定表行固定为 "OK   <name>  <detail>"（detail 为空也留两个空格）；
//   · DetailStyle::Compact —— detail 为空时不追加分隔，非空时追加两个空格。
//   这两种排版都是既有报告的实际格式，不能合并成一种（否则 diff 会整表变化）。
//
// 线程模型：单线程使用（与既有探针一致）；本类不做同步。

#include <windows.h>

#include <cstdio>
#include <string>

#include "common/Log.h"
#include "common/Util.h"

namespace mf {
namespace probe {

enum class DetailStyle { Padded, Compact };

class Gate {
 public:
  explicit Gate(const wchar_t* tag, DetailStyle style = DetailStyle::Padded,
                bool keepTable = true)
      : tag_(tag), style_(style), keepTable_(keepTable) {}

  // 探针直接读写这三个字段（沿用 g_checks / g_bad / g_table 的旧写法）
  int checks = 0;
  int bad = 0;
  std::wstring table;

  void Clear() {
    checks = 0;
    bad = 0;
    table.clear();
  }

  void Row(const std::wstring& s) {
    if (keepTable_) table += s + L"\n";
  }

  void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
    ++checks;
    if (!cond) ++bad;
    if (keepTable_) {
      table += cond ? L"OK   " : L"FAIL ";
      table += name;
      if (style_ == DetailStyle::Padded || !detail.empty()) {
        table += L"  ";
        table += detail;
      }
      table += L"\n";
    }
    Log::Info(L"[" + tag_ + (cond ? L"] OK   " : L"] FAIL ") + name + L" " + detail);
  }

  void Check(const wchar_t* name, bool cond, const std::wstring& detail = L"") {
    Check(std::wstring(name), cond, detail);
  }

  // 写 UTF-8 无 BOM 判定表；失败时**叫出来**（静默失败会让"证据缺失"看不出来）。
  bool Write(const std::wstring& dir, const std::wstring& file, const std::wstring& text) {
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring path = dir + L"\\" + file;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      Log::Error(L"[" + tag_ + L"] 报告写不出来: " + LastErrorText() + L"  path=" + path);
      return false;
    }
    const int need = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0,
                                         nullptr, nullptr);
    std::string u8((size_t)(need > 0 ? need : 0), '\0');
    if (need > 0) {
      WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), u8.data(), need, nullptr,
                          nullptr);
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(h, u8.data(), (DWORD)u8.size(), &written, nullptr);
    CloseHandle(h);
    return ok != FALSE && written == u8.size();
  }

 private:
  std::wstring tag_;
  DetailStyle style_ = DetailStyle::Padded;
  bool keepTable_ = true;
};

// ---- 探针共用小工具（原先在 2–3 个文件里各复制一份）----

inline std::wstring Fmt(double v, int digits = 2) {
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, (L"%." + std::to_wstring(digits) + L"f").c_str(), v);
  return buf;
}

inline std::wstring RectStr(const RECT& r) {
  wchar_t b[96];
  swprintf_s(b, L"(%ld,%ld)-(%ld,%ld) %ldx%ld", r.left, r.top, r.right, r.bottom,
             r.right - r.left, r.bottom - r.top);
  return b;
}

inline RECT MakeRect(int l, int t, int w, int h) {
  RECT r{};
  r.left = l;
  r.top = t;
  r.right = l + w;
  r.bottom = t + h;
  return r;
}

}  // namespace probe
}  // namespace mf
