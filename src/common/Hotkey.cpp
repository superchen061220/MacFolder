#include "common/Hotkey.h"

#include <vector>

#include "common/Util.h"

namespace mf {
namespace {

std::wstring Trim(std::wstring_view s) {
  size_t b = 0, e = s.size();
  while (b < e && (s[b] == L' ' || s[b] == L'\t')) ++b;
  while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t')) --e;
  return std::wstring(s.substr(b, e - b));
}

// 主键名表（规范化后大写，与 keyName 一致）
struct KeyRow {
  const wchar_t* name;
  UINT vk;
};
const KeyRow kKeys[] = {
    {L"SPACE", VK_SPACE},       {L"TAB", VK_TAB},
    {L"ESC", VK_ESCAPE},        {L"ESCAPE", VK_ESCAPE},
    {L"ENTER", VK_RETURN},      {L"RETURN", VK_RETURN},
    {L"BACKSPACE", VK_BACK},    {L"DELETE", VK_DELETE},
    {L"INSERT", VK_INSERT},     {L"HOME", VK_HOME},
    {L"END", VK_END},           {L"PAGEUP", VK_PRIOR},
    {L"PAGEDOWN", VK_NEXT},     {L"UP", VK_UP},
    {L"DOWN", VK_DOWN},         {L"LEFT", VK_LEFT},
    {L"RIGHT", VK_RIGHT},       {L"PRINTSCREEN", VK_SNAPSHOT},
    {L"PAUSE", VK_PAUSE},       {L"←", VK_LEFT},
    {L"→", VK_RIGHT},           {L"↑", VK_UP},
    {L"↓", VK_DOWN},
};

bool KeyFromName(const std::wstring& raw, UINT* vk, std::wstring* canon) {
  const std::wstring up = ToLower(raw);
  std::wstring upper;
  upper.reserve(up.size());
  for (wchar_t c : up) upper.push_back((wchar_t)towupper(c));

  for (const auto& k : kKeys) {
    if (upper == k.name) {
      *vk = k.vk;
      *canon = upper;
      return true;
    }
  }
  // F1–F24
  //   ⚠ 2026-11-01：必须**整段**都是数字。修前用 `_wtoi(upper+1)` 做前缀解析，
  //   `Ctrl+F1xyz` / `Ctrl+F2.5` 都会被"成功"解析成 F1/F2 并规范化写回配置 ——
  //   违反本文件头写的"解析失败就 ok=false，不猜、不部分接受"。
  if ((upper.size() == 2 || upper.size() == 3) && upper[0] == L'F' &&
      upper[1] >= L'1' && upper[1] <= L'9') {
    int n = upper[1] - L'0';
    if (upper.size() == 3) {
      if (upper[2] < L'0' || upper[2] > L'9') return false;
      n = n * 10 + (upper[2] - L'0');
    }
    if (n <= 24) {
      *vk = static_cast<UINT>(VK_F1 + n - 1);
      *canon = upper;
      return true;
    }
  }
  // A–Z / 0–9（单字符）
  if (upper.size() == 1) {
    const wchar_t c = upper[0];
    if (c >= L'A' && c <= L'Z') {
      *vk = (UINT)c;
      *canon = upper;
      return true;
    }
    if (c >= L'0' && c <= L'9') {
      *vk = (UINT)c;
      *canon = upper;
      return true;
    }
  }
  return false;
}

}  // namespace

HotkeySpec ParseHotkey(std::wstring_view text) {
  HotkeySpec out;
  const std::wstring whole = Trim(text);
  if (whole.empty()) return out;

  std::vector<std::wstring> parts;
  size_t start = 0;
  while (true) {
    const size_t p = whole.find(L'+', start);
    parts.push_back(Trim(whole.substr(start, p == std::wstring::npos ? std::wstring::npos : p - start)));
    if (p == std::wstring::npos) break;
    start = p + 1;
  }
  if (parts.size() < 2) return out;   // 裸键拒绝

  std::wstring canonKey;
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::wstring low = ToLower(parts[i]);
    const bool isLast = (i + 1 == parts.size());
    // 2026-11-01：重复修饰键拒绝（`Ctrl+Ctrl+A` 修前被接受，mods 幂等 ⇒ 静默吞掉一个错字）
    UINT modBit = 0;
    if (low == L"ctrl" || low == L"control") {
      if (isLast) return out;
      modBit = MOD_CONTROL;
    } else if (low == L"alt") {
      if (isLast) return out;
      modBit = MOD_ALT;
    } else if (low == L"shift") {
      if (isLast) return out;
      modBit = MOD_SHIFT;
    } else if (low == L"win") {
      if (isLast) return out;
      modBit = MOD_WIN;
    }
    if (modBit) {
      if (out.mods & modBit) return out;   // 同一个修饰键出现两次 ⇒ 拒绝，不猜
      out.mods |= modBit;
      continue;
    }
    {
      if (!isLast) return out;   // 主键必须在最后
      if (!KeyFromName(parts[i], &out.vk, &canonKey)) return out;
    }
  }
  if (out.mods == 0 || out.vk == 0) return out;
  // MOD_NOREPEAT：按住不连发（一次按下只呼出/隐藏一次）
  out.mods |= MOD_NOREPEAT;
  out.ok = true;
  return out;
}

std::wstring FormatHotkey(const HotkeySpec& spec) {
  if (!spec.ok) return L"";
  std::wstring out;
  auto add = [&out](const wchar_t* s) {
    if (!out.empty()) out += L"+";
    out += s;
  };
  if (spec.mods & MOD_CONTROL) add(L"Ctrl");
  if (spec.mods & MOD_ALT) add(L"Alt");
  if (spec.mods & MOD_SHIFT) add(L"Shift");
  if (spec.mods & MOD_WIN) add(L"Win");

  const UINT vk = spec.vk;
  std::wstring key;
  if (vk >= VK_F1 && vk <= VK_F24) {
    key = L"F" + std::to_wstring(vk - VK_F1 + 1);
  } else if ((vk >= L'A' && vk <= L'Z') || (vk >= L'0' && vk <= L'9')) {
    key.assign(1, (wchar_t)vk);
  } else {
    for (const auto& k : kKeys) {
      if (k.vk == vk) {
        key = k.name;
        break;
      }
    }
  }
  if (key.empty()) return L"";
  add(key.c_str());
  return out;
}

}  // namespace mf
