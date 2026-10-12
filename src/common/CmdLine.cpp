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

bool CmdLine::IsProbeRun() const {
  static const wchar_t* kProbes[] = {
      L"probe-desktop-layer", L"probe-duplication", L"probe-dwm-backdrop", L"probe-glass-chain",
      L"probe-icons", L"probe-shortcuts", L"test-launch", L"test-expand", L"test-drop",
      L"test-undo", L"test-crash", L"help", L"version"};
  for (auto& s : switches) {
    for (auto* p : kProbes) {
      if (s == p) return true;
    }
  }
  for (auto& k : kv) {
    for (auto* p : kProbes) {
      if (k.first == p) return true;
    }
  }
  return false;
}

}  // namespace mf
