#include "common/CmdLine.h"

#include <windows.h>

namespace mf {
namespace {

// 简易分词：按空白切，支持 "带引号的 参数"
//   ⚠ 2026-11-01 修复：修前只有"token 以引号开头"时才剥引号，于是
//   `--config="C:\a b\f.json"` 会在空格处断成两个 token（值变成 `"C:\a`），
//   带空格的夹具/诊断路径全部解析错。现在统一按"引号只做分组、不保留"扫描，
//   `"a b"` 与 `--k="a b"` 都得到一个 token。
std::vector<std::wstring> Tokenize(std::wstring_view s) {
  std::vector<std::wstring> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && iswspace(s[i])) ++i;
    if (i >= s.size()) break;
    std::wstring tok;
    bool inQuote = false;
    while (i < s.size()) {
      const wchar_t c = s[i];
      if (c == L'"') {          // 引号只切换分组状态，不进 token
        inQuote = !inQuote;
        ++i;
        continue;
      }
      if (!inQuote && iswspace(c)) break;
      tok.push_back(c);
      ++i;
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
