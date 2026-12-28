#pragma once
// MacFolder · common/Util.h
// B1：横切小工具 —— HRESULT 可读化、窗口信息 dump、文件存在性、时间戳。
// 与附录 C.2 红线 4（解码放大）配套的尺寸上限也放这里，供 B2′ 起使用。

#include <windows.h>

#include <string>
#include <string_view>

namespace mf {

bool SystemPrefersDarkApps();

std::wstring HrText(HRESULT hr);        // "0x80070057 (E_INVALIDARG)" 之类
std::wstring LastErrorText();           // GetLastError 的可读形式

// 2026-10-25 整理：原先 Hotkey / ProcessWatcher / CoexistScan 各有一份 Lower，
//   b5 的 ItemModel / UndoStack 各有一份 FileNameOf —— 收进公共小工具。
std::wstring ToLower(std::wstring_view s);
std::wstring FileNameOf(std::wstring_view path);   // 取最后一段（含扩展名）；无分隔符则原样

bool FileExists(std::wstring_view path);
bool DirExists(std::wstring_view path);

// 单调时钟（ms），用于帧时/耗时统计
double NowMs();

// 窗口信息快照（探针输出用）
struct WindowInfo {
  HWND hwnd = nullptr;
  std::wstring cls;
  std::wstring title;
  DWORD pid = 0;
  DWORD tid = 0;
  LONG_PTR style = 0;
  LONG_PTR exStyle = 0;
  RECT rect{};
  bool visible = false;
  bool cloaked = false;
};
WindowInfo QueryWindow(HWND hwnd);

// 安全上限（附录 C.2 红线 4）：图标/图片解码前先查尺寸
constexpr int kMaxImageDim = 4096;

}  // namespace mf
