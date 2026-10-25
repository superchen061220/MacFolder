#include "common/Util.h"

#include <dwmapi.h>
#include <objbase.h>

#include <chrono>
#include <cstdio>
#include <cwctype>

#pragma comment(lib, "dwmapi.lib")

namespace mf {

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
