#include "common/CmdLine.h"

#include <windows.h>

namespace mf {
namespace {

// 简易分词：按空白切，支持 "带引号的 参数"
std::vector<std::wstring> Tokenize(std::wstring_view s) {
  std::vector<std::wstring> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && iswspace(s[i])) ++i;
    if (i >= s.size()) break;
    std::wstring tok;
    if (s[i] == L'"') {
      ++i;
      while (i < s.size() && s[i] != L'"') { tok.push_back(s[i]); ++i; }
      if (i < s.size()) ++i;  // 跳过收尾引号
    } else {
      while (i < s.size() && !iswspace(s[i])) { tok.push_back(s[i]); ++i; }
    }
    out.push_back(std::move(tok));
  }
  return out;
}

}  // namespace

CmdLine CmdLine::Parse(std::wstring_view cmdline) {
  CmdLine c;
  for (auto& t : Tokenize(cmdline)) {
    if (t.size() < 2 || t[0] != L'-' || t[1] != L'-') continue;
    std::wstring body = t.substr(2);
    auto eq = body.find(L'=');
    if (eq == std::wstring::npos) {
      c.switches.push_back(body);
      c.kv.emplace_back(body, std::wstring{});
    } else {
      c.kv.emplace_back(body.substr(0, eq), body.substr(eq + 1));
    }
  }
  return c;
}

bool CmdLine::Has(std::wstring_view name) const {
  for (auto& k : kv) {
    if (k.first == name) return true;
  }
  return false;
}

std::wstring CmdLine::Get(std::wstring_view name, std::wstring_view def) const {
  for (auto& k : kv) {
    if (k.first == name) return k.second;
  }
  return std::wstring(def);
}

namespace {

bool StartsWith(const std::wstring& s, const wchar_t* p) {
  const size_t n = wcslen(p);
  return s.size() >= n && s.compare(0, n, p) == 0;
}

// 2026-10-30（KI-265）：改成**前缀判定**。原先是 13 个名字的硬编码清单，早已过期 ——
//   缺 test-widget / test-render / test-layout / test-config / test-app / test-crashdump /
//   test-material / test-capture / test-settings / probe-* / dump-* / capture-region …
//   而它是"这次调用是不是夹具"的唯一判据（现在还被用来决定日志写哪儿），漏一项就会
//   让那支夹具把日志写进用户的 %APPDATA%（实测已积累 700+ 个 -p<pid>.log）。
//   前缀判定以后新增 test-xxx 自动归入，不需要再维护清单。
bool IsFixtureSwitch(const std::wstring& s) {
  return StartsWith(s, L"probe-") || StartsWith(s, L"test-") || StartsWith(s, L"dump-") ||
         s == L"capture-region" || s == L"crash-test" || s == L"save-loop" ||
         s == L"help" || s == L"version";
}

}  // namespace

bool CmdLine::IsProbeRun() const {
  for (auto& s : switches) {
    if (IsFixtureSwitch(s)) return true;
  }
  for (auto& k : kv) {
    if (IsFixtureSwitch(k.first)) return true;
  }
  return false;
}

}  // namespace mf
