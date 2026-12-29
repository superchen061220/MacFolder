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

bool Autostart::ReadSnapshot(AutostartSnapshot* out, std::wstring* err,
                             const std::wstring& valueName) {
  if (!out) return false;
  *out = AutostartSnapshot{};
  HKEY key = nullptr;
  const LONG open = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key);
  if (open == ERROR_FILE_NOT_FOUND) return true;
  if (open != ERROR_SUCCESS) {
    if (err) *err = L"读取 HKCU Run 失败: " + HrText(HRESULT_FROM_WIN32(open));
    return false;
  }
  DWORD type = 0, bytes = 0;
  LONG rc = RegQueryValueExW(key, valueName.c_str(), nullptr, &type, nullptr, &bytes);
  if (rc == ERROR_FILE_NOT_FOUND) {
    RegCloseKey(key);
    return true;
  }
  if (rc != ERROR_SUCCESS || bytes > 65540u) {
    RegCloseKey(key);
    if (err) *err = L"查询 Run 原值失败: " + HrText(HRESULT_FROM_WIN32(rc));
    return false;
  }
  std::vector<BYTE> buf(bytes);
  if (bytes > 0) {
    rc = RegQueryValueExW(key, valueName.c_str(), nullptr, &type, buf.data(), &bytes);
  }
  RegCloseKey(key);
  if (rc != ERROR_SUCCESS) {
    if (err) *err = L"读取 Run 原值失败: " + HrText(HRESULT_FROM_WIN32(rc));
    return false;
  }
  buf.resize(bytes);
  out->existed = true;
  out->type = type;
  out->data = std::move(buf);
  return true;
}

bool Autostart::RestoreSnapshot(const AutostartSnapshot& snap, std::wstring* err,
                                const std::wstring& valueName) {
  HKEY key = nullptr;
  const LONG open = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                                    nullptr, &key, nullptr);
  if (open != ERROR_SUCCESS) {
    if (err) *err = L"打开 HKCU Run 恢复原值失败: " + HrText(HRESULT_FROM_WIN32(open));
    return false;
  }
  LONG rc = ERROR_SUCCESS;
  if (snap.existed) {
    const BYTE* ptr = snap.data.empty() ? nullptr : snap.data.data();
    rc = RegSetValueExW(key, valueName.c_str(), 0, snap.type, ptr, (DWORD)snap.data.size());
  } else {
    rc = RegDeleteValueW(key, valueName.c_str());
    if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
  }
  RegCloseKey(key);
  if (rc != ERROR_SUCCESS) {
    if (err) *err = L"恢复 Run 原值失败: " + HrText(HRESULT_FROM_WIN32(rc));
    return false;
  }
  return true;
}

AutostartCommitResult Autostart::ApplyWithPersist(
    bool allowSave, bool wantEnabled, const std::function<bool()>& persistFn,
    const std::function<bool(AutostartSnapshot*, std::wstring*)>& snapshotFn,
    const std::function<bool(bool, std::wstring*)>& setEnabledFn,
    const std::function<bool(const AutostartSnapshot&, std::wstring*)>& restoreFn) {
  AutostartCommitResult out;
  if (!allowSave) {
    out.persistFailed = true;
    return out;
  }

  AutostartSnapshot prev{};
  std::wstring snapErr;
  const bool snapOk =
      snapshotFn ? snapshotFn(&prev, &snapErr) : ReadSnapshot(&prev, &snapErr);
  if (!snapOk) {
    out.registryFailed = true;
    out.error = snapErr;
    return out;
  }

  std::wstring regErr;
  const bool regOk =
      setEnabledFn ? setEnabledFn(wantEnabled, &regErr) : SetEnabled(wantEnabled, &regErr);
  if (!regOk) {
    out.registryFailed = true;
    out.error = regErr;
    return out;
  }

  if (!persistFn || !persistFn()) {
    std::wstring rollbackErr;
    const bool rolledBack =
        restoreFn ? restoreFn(prev, &rollbackErr) : RestoreSnapshot(prev, &rollbackErr);
    if (!rolledBack) {
      Log::Error(L"Autostart: 落盘失败后恢复注册表原值失败 " + rollbackErr);
    }
    out.persistFailed = true;
    return out;
  }

  out.ok = true;
  return out;
}

}  // namespace mf
