#include "app/Autostart.h"

#include "common/Log.h"
#include "common/Util.h"

namespace mf {

std::wstring Autostart::CurrentCommand() {
  constexpr DWORD limit = 32768;
  for (DWORD capacity = 260;; capacity = capacity > limit / 2 ? limit : capacity * 2) {
    std::wstring exe(capacity, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, exe.data(), capacity);
    if (!n) return {};
    if (n < capacity) {
      exe.resize(n);
      return L"\"" + exe + L"\"";
    }
    if (capacity == limit) return {};
  }
}

bool Autostart::IsEnabled(const std::wstring& valueName, std::wstring* rawValue) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
  DWORD type = 0, bytes = 0;
  LONG rc = RegQueryValueExW(key, valueName.c_str(), nullptr, &type, nullptr, &bytes);
  // 最长路径另加两侧引号和终止符。保留原有的 REG_SZ 类型限制。
  if (rc != ERROR_SUCCESS || type != REG_SZ || bytes > 32770 * sizeof(wchar_t)) {
    RegCloseKey(key);
    return false;
  }
  std::wstring value(bytes / sizeof(wchar_t) + 1, L'\0');
  rc = RegQueryValueExW(key, valueName.c_str(), nullptr, &type,
                        reinterpret_cast<BYTE*>(value.data()), &bytes);
  RegCloseKey(key);
  if (rc != ERROR_SUCCESS || type != REG_SZ || bytes % sizeof(wchar_t)) return false;
  value.resize(wcslen(value.c_str()));
  if (rawValue) *rawValue = value;

  // 命令行比对：路径同一但参数不同（或换过安装目录）都应视为"需要重写"
  const std::wstring want = CurrentCommand();
  if (want.empty()) return false;
  return _wcsicmp(value.c_str(), want.c_str()) == 0;
}

bool Autostart::SetEnabled(bool on, std::wstring* err, const std::wstring& valueName) {
  HKEY key = nullptr;
  const LONG open = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                                    nullptr, &key, nullptr);
  if (open != ERROR_SUCCESS) {
    if (err) *err = L"打开 HKCU Run 失败: " + HrText(HRESULT_FROM_WIN32(open));
    Log::Error(L"Autostart: 打不开 HKCU\\...\\Run rc=" + std::to_wstring(open));
    return false;
  }

  LONG rc = ERROR_SUCCESS;
  if (on) {
    const std::wstring cmd = CurrentCommand();
    if (cmd.empty()) {
      RegCloseKey(key);
      if (err) *err = L"取不到 exe 路径";
      return false;
    }
    // REG_SZ + 含末尾 '\0'
    rc = RegSetValueExW(key, valueName.c_str(), 0, REG_SZ, (const BYTE*)cmd.c_str(),
                        (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
  } else {
    rc = RegDeleteValueW(key, valueName.c_str());
    if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;   // 本来就没有 = 已经处于关闭态
  }
  RegCloseKey(key);

  if (rc != ERROR_SUCCESS) {
    // 2026-10-25（P3）：RegCloseKey 之后 GetLastError 可能已变；用 rc 本身给准确错误。
    if (err) *err = L"写/删 Run 值失败: " + HrText(HRESULT_FROM_WIN32(rc));
    Log::Error(L"Autostart: 写/删 Run 值失败 rc=" + std::to_wstring(rc));
    return false;
  }
  Log::Info(std::wstring(L"Autostart: ") + (on ? L"已开启" : L"已关闭") + L"（值名 " + valueName +
            L"，命令 " + CurrentCommand() + L"）");
  return true;
}

}  // namespace mf
