#include "probe/ProbeB5/Fixture.h"
#include <shellapi.h>

namespace mf::probe::b5tests {
// 建一个临时测试根目录（**绝不碰用户的 %APPDATA% 真实配置**，见 b5-test-config 的教训）
std::wstring MakeSandbox(const std::wstring& sub) {
  wchar_t tmp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring root = std::wstring(tmp) + L"mf-b5-" + sub;
  // 每次清空重建：残留会让"顺序落盘正确"这类判定变成假绿
  //
  // ⚠⚠ SHFileOperation 的 pFrom 必须是**双空结尾**（路径尾 \0 + 列表结束 \0）。
  //   第一版只 push 了一个 \0 —— 那会让 SHFileOperation 越过字符串末尾继续读，
  //   属于未定义行为（这里必须按文档写死，不能"看起来能跑"就算）。
  //   另外：**只删本探针自己建的那个目录**（名字前缀写死并用绝对路径比对），
  //   任何情况下都不去删别的路径 —— 探针不能有"删错东西"的可能。
  const std::wstring expectPrefix = std::wstring(tmp) + L"mf-b5-";
  if (root.rfind(expectPrefix, 0) == 0 && root.size() > expectPrefix.size()) {
    std::wstring from = root;
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    SHFileOperationW(&op);
  }
  CreateDirectoryW(root.c_str(), nullptr);
  CreateDirectoryW((root + L"\\src").c_str(), nullptr);
  CreateDirectoryW((root + L"\\owned").c_str(), nullptr);
  return root;
}

// 造一个真实的源文件（拖入用它当"用户从桌面拖进来的文件"）
std::wstring MakeFile(const std::wstring& path, const std::string& content) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::wstring();
  DWORD w = 0;
  WriteFile(h, content.data(), (DWORD)content.size(), &w, nullptr);
  CloseHandle(h);
  return path;
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::string ReadContent(const std::wstring& p) {
  HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::string();
  char buf[256]{};
  DWORD n = 0;
  ReadFile(h, buf, (DWORD)sizeof(buf), &n, nullptr);
  CloseHandle(h);
  return std::string(buf, n);
}

std::vector<std::wstring> Paths(const std::vector<b5::Item>& v) {
  std::vector<std::wstring> o;
  for (const auto& i : v) o.push_back(i.path);
  return o;
}

std::wstring LeafName(const std::wstring& p) {
  const size_t s = p.find_last_of(L"\\/");
  return s == std::wstring::npos ? p : p.substr(s + 1);
}

std::wstring JoinLeaves(const std::vector<b5::Item>& v) {
  std::wstring s;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) s += L",";
    s += LeafName(v[i].path);
  }
  return s;
}

// 从磁盘配置里读回条目顺序（**A11/A15 的"落盘正确"就是比它**）
bool ReadPersistedOrder(const ConfigStore& store, std::vector<std::wstring>* out) {
  ConfigStore re;
  re.path = store.path;
  std::wstring err;
  if (!re.Load(&err)) return false;
  if (out) {
    out->clear();
    if (!re.cfg.folders.empty()) {
      for (const auto& it : re.cfg.folders[0].items) out->push_back(it.path);
    }
  }
  return true;
}

// 关掉动画：B5 的判定与动画无关，开着只会拖慢并引入时序噪声（与 --test-widget 同一纪律）
void Quiesce(FolderWindow* w) {
  w->animatorForTest().SetAnimationsEnabledForTest(false);
}


}  // namespace mf::probe::b5tests
