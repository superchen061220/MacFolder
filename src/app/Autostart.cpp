#include "app/Autostart.h"

#include "common/Log.h"
#include "common/Util.h"

namespace mf {

std::wstring Autostart::CurrentCommand() {
  wchar_t exe[MAX_PATH]{};
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return L"";
  return L"\"" + std::wstring(exe, n) + L"\"";
}

bool Autostart::IsEnabled(const std::wstring& valueName, std::wstring* rawValue) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
  wchar_t buf[1024]{};
  DWORD type = 0;
  DWORD bytes = sizeof(buf) - sizeof(wchar_t);
  const LONG rc = RegQueryValueExW(key, valueName.c_str(), nullptr, &type, (LPBYTE)buf, &bytes);
  RegCloseKey(key);
  if (rc != ERROR_SUCCESS || type != REG_SZ) return false;
  const std::wstring value = buf;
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
    if (err) *err = L"打开 HKCU Run 失败: " + LastErrorText();
    Log::Error(L"Autostart: 打不开 HKCU\\...\\Run");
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
