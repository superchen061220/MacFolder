#pragma once
// MacFolder · common/Hotkey.h
// B6（F1/D15）：全局热键的**文本口径**解析与格式化。
//
// 为什么放在 common 而不是 app：
//   · ConfigStore 读 `settings.hotkey` 时要按 §7.1.1 纪律 3 做取值校验（非法值回落 + 记录原值）；
//   · App 用它去 RegisterHotKey。
//   两处必须走**同一份**解析（KI-102 同族纪律），否则"配置校验通过、注册却失败"会互相打脸。
//
// 口径：修饰键 + 主键，用 '+' 连接，大小写不敏感。
//   修饰键：Ctrl/Control · Alt · Shift · Win（Win 会同时置 MOD_WIN）
//   主键：A–Z · 0–9 · F1–F24 · Space · Tab · Esc · Enter · Backspace · Delete · Insert ·
//         Home · End · PageUp · PageDown · ←/→/↑/↓ · PrintScreen · Pause
//   必须**至少含一个修饰键**（避免把裸键变成全局热键把系统锁死）。

#include <windows.h>

#include <string>
#include <string_view>

namespace mf {

struct HotkeySpec {
  UINT mods = 0;   // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
  UINT vk = 0;     // 虚拟键码
  bool ok = false; // 解析是否成功
};

// 解析失败返回 ok=false（不猜、不部分接受）
HotkeySpec ParseHotkey(std::wstring_view text);

// 规范化文本（修饰键顺序固定 Ctrl+Alt+Shift+Win，主键大写）
std::wstring FormatHotkey(const HotkeySpec& spec);

// 默认键位（D15）
inline constexpr const wchar_t* kDefaultHotkey = L"Ctrl+Alt+Space";

}  // namespace mf
