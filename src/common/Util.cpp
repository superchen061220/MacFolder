#include "common/Util.h"

#include <dwmapi.h>
#include <objbase.h>

#include <chrono>
#include <cstdio>
#include <cwctype>

#pragma comment(lib, "dwmapi.lib")

namespace mf {
// ---- B7b-1（2026-10-24）：主题（settings.theme）----
//   `auto` 的判据 = 系统"应用使用浅色主题"（HKCU\...\Themes\Personalize\AppsUseLightTheme）。
//   ⚠ 读的是 **AppsUseLightTheme**（应用/任务栏），不是 SystemUsesLightTheme（任务栏/开始菜单）：
//     挂件属于"应用"，跟错旋钮会在"系统深色 + 应用浅色"的机器上给出反的结果。
//   ⚠ 读不到（缺键/非 Windows 默认布局）⇒ 回落深色档 = 现有产品形态，不猜。
bool SystemPrefersDarkApps() {
  HKEY k = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                    KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) {
    return true;
  }
  DWORD v = 1, sz = sizeof(v), type = 0;
  const LSTATUS st = RegQueryValueExW(k, L"AppsUseLightTheme", nullptr, &type, (LPBYTE)&v, &sz);
  RegCloseKey(k);
  if (st != ERROR_SUCCESS || type != REG_DWORD) return true;
  return v == 0;  // 1 = 应用用浅色 ⇒ 内容要深字
}


std::wstring HrText(HRESULT hr) {
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, L"0x%08X", (unsigned)hr);
  std::wstring s = buf;
  if (HRESULT_FACILITY(hr) == FACILITY_WIN32) {
    s += L" (win32 " + std::to_wstring(HRESULT_CODE(hr)) + L")";
  }
  return s;
}

std::wstring LastErrorText() { return HrText(HRESULT_FROM_WIN32(GetLastError())); }

std::wstring ToLower(std::wstring_view s) {
  std::wstring out(s);
  for (auto& c : out) c = (wchar_t)towlower(c);
  return out;
}

std::wstring FileNameOf(std::wstring_view path) {
  const size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring_view::npos ? std::wstring(path)
                                          : std::wstring(path.substr(slash + 1));
}

bool FileExists(std::wstring_view path) {
  if (path.empty()) return false;
  DWORD a = GetFileAttributesW(std::wstring(path).c_str());
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(std::wstring_view path) {
  if (path.empty()) return false;
  DWORD a = GetFileAttributesW(std::wstring(path).c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

double NowMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

WindowInfo QueryWindow(HWND hwnd) {
  WindowInfo wi;
  wi.hwnd = hwnd;
  if (!hwnd) return wi;

  wchar_t cls[256]{};
  GetClassNameW(hwnd, cls, 256);
  wi.cls = cls;

  wchar_t title[512]{};
  GetWindowTextW(hwnd, title, 512);
  wi.title = title;

  wi.tid = GetWindowThreadProcessId(hwnd, &wi.pid);
  wi.style = GetWindowLongPtrW(hwnd, GWL_STYLE);
  wi.exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  GetWindowRect(hwnd, &wi.rect);
  wi.visible = IsWindowVisible(hwnd) != FALSE;

  // cloaked：Win10+ 虚拟桌面/多桌面 hiding 的判据
  int cloaked = 0;
  if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
    wi.cloaked = cloaked != 0;
  }
  return wi;
}

}  // namespace mf
