// MacFolder · tools/recheck/b5-test-config.cpp
// B5 · ConfigStore items[] 往返测试（独立小程，**不进产品 exe**）
//
// 为什么新建而不是改 test-config.cpp：那一格是 B1 时期的**诊断**工具，直接读写真实的
//   %APPDATA%\MacFolder\folders.json —— 拿它当门禁会污染用户配置（一个夹具不该有副作用）。
//   本格只操作调用方给的**独立工作目录**，可反复跑。
//
// 构建：tools/recheck/build-tests.cmd（test-*.cpp / b5-test-*.cpp 各成一格）
// 用法：b5-test-config.exe <workdir>
// 退出码：0 = 全部通过；2 = 有 FAIL

#include <cstdio>
#include <string>
#include <vector>

#include <windows.h>

#include "common/Json.h"
#include "config/ConfigStore.h"

namespace {

int g_checks = 0;
int g_fails = 0;

void Check(bool ok, const std::wstring& what, const std::wstring& detail = L"") {
  ++g_checks;
  if (!ok) ++g_fails;
  std::wstring line = ok ? L"PASS " : L"FAIL ";
  line += what;
  if (!detail.empty()) line += L"  |  " + detail;
  line += L"\n";
  fwprintf(ok ? stdout : stderr, L"%ls", line.c_str());
}

bool WriteText(const std::wstring& path, const std::string& utf8) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD w = 0;
  const BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &w, nullptr);
  CloseHandle(h);
  return ok && w == utf8.size();
}

std::string ReadText(const std::wstring& path) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::string();
  LARGE_INTEGER sz{};
  GetFileSizeEx(h, &sz);
  std::string out((size_t)sz.QuadPart, '\0');
  DWORD r = 0;
  ReadFile(h, out.data(), (DWORD)out.size(), &r, nullptr);
  CloseHandle(h);
  out.resize(r);
  return out;
}

std::vector<std::wstring> ItemPaths(const mf::MiniConfig& c) {
  std::vector<std::wstring> v;
  for (const auto& i : c.items) v.push_back(i.path);
  return v;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) {
    fwprintf(stderr, L"usage: b5-test-config.exe <workdir>\n");
    return 3;
  }
  const std::wstring dir = argv[1];
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring cfgPath = dir + L"\\folders.json";

  // ---------------- 1) 老格式（纯 B1，无 items）必须照旧 ----------------
  {
    const std::string legacy =
        "{\n  \"folder\": {\n    \"id\": \"g-01\",\n    \"label\": \"文件夹\",\n"
        "    \"lastMonitor\": \"\\\\\\\\.\\\\DISPLAY1\",\n    \"name\": \"程序文件夹\",\n"
        "    \"positions\": { \"\\\\\\\\.\\\\DISPLAY1\": { \"x\": 10, \"y\": 20 } }\n  },\n"
        "  \"schema\": 2\n}\n";
    WriteText(cfgPath, legacy);

    mf::ConfigStore st;
    st.path = cfgPath;
    std::wstring err;
    Check(st.Load(&err), L"老格式可载入", err);
    Check(!st.cfg.hasItems, L"老格式：hasItems == false（不是「空配置」）");
    Check(st.cfg.items.empty(), L"老格式：items 为空");
    Check(st.cfg.positions.size() == 1 && st.cfg.positions[0].second.x == 10,
          L"老格式：位置照常读出");

    const bool sok = st.SaveAtomic(&err);
    Check(sok, L"老格式可保存", err);
    const std::string after = ReadText(cfgPath);
    Check(after.find("\"items\"") == std::string::npos,
          L"老格式保存后**不出现** items 键（未配置 ≠ 空配置）");
    Check(after.find("\"label\"") != std::string::npos, L"老格式保存后 label 仍在");
    Check(after.find("\"positions\"") != std::string::npos, L"老格式保存后 positions 仍在");
  }

  // ---------------- 2) items 往返：顺序、字段、规范化 ----------------
  {
    mf::ConfigStore st;
    st.path = cfgPath;
    st.cfg.hasItems = true;
    // 故意乱序 + 有洞 + 同 order 并列
    st.cfg.items = {
        {L"C:\\a\\third.exe", 7, L"", L""},
        {L"C:\\a\\first.exe", 0, L"显示名", L""},
        {L"C:\\a\\second.exe", 3, L"", L""},
        {L"C:\\a\\tieA.exe", 3, L"", L""},
    };
    mf::NormalizeItems(&st.cfg);
    const auto p1 = ItemPaths(st.cfg);
    Check(p1.size() == 4 && p1[0] == L"C:\\a\\first.exe" && p1[1] == L"C:\\a\\second.exe" &&
              p1[2] == L"C:\\a\\tieA.exe" && p1[3] == L"C:\\a\\third.exe",
          L"NormalizeItems：按 order 升序、同 order 保持原相对次序");
    bool contiguous = true;
    for (size_t i = 0; i < st.cfg.items.size(); ++i)
      if (st.cfg.items[i].order != (int)i) contiguous = false;
    Check(contiguous, L"NormalizeItems：order 重编为 0..n-1（无洞）");

    std::wstring err;
    Check(st.SaveAtomic(&err), L"items 保存成功", err);

    mf::ConfigStore re;
    re.path = cfgPath;
    std::wstring rerr;
    Check(re.Load(&rerr), L"items 可回读", rerr);
    Check(re.cfg.hasItems, L"回读：hasItems == true");
    Check(ItemPaths(re.cfg) == p1, L"回读：条目顺序与写入一致（顺序落盘正确）");
    Check(!re.cfg.items.empty() && re.cfg.items[0].display == L"显示名",
          L"回读：display 字段保留（UTF-16 中文往返）");

    const std::string t = ReadText(cfgPath);
    Check(t.find("\"order\"") != std::string::npos, L"落盘文本含 order 字段");
    Check(t.find("\"display\"") != std::string::npos, L"落盘文本含 display 字段");
    Check(t.find("\"icon\"") != std::string::npos, L"落盘文本含 icon 字段");
  }

  // ---------------- 3) 显式空配置：必须写出 items: [] ----------------
  {
    mf::ConfigStore st;
    st.path = cfgPath;
    st.cfg.hasItems = true;
    st.cfg.items.clear();
    std::wstring err;
    Check(st.SaveAtomic(&err), L"空 items 保存成功", err);
    const std::string t = ReadText(cfgPath);
    Check(t.find("\"items\"") != std::string::npos,
          L"显式空配置：写出 items 数组（与「未配置」区分开）");
    mf::ConfigStore re;
    re.path = cfgPath;
    std::wstring rerr;
    Check(re.Load(&rerr), L"空 items 可回读", rerr);
    Check(re.cfg.hasItems && re.cfg.items.empty(), L"回读：hasItems=true 且 items 为空");
  }

  // ---------------- 4) 坏输入（对抗性）----------------
  {
    const std::string bad =
        "{\"schema\":2,\"folder\":{\"id\":\"g\",\"items\":["
        "{\"path\":\"C:\\\\ok.exe\",\"order\":0},"
        "{\"path\":\"\",\"order\":1},"
        "{\"order\":2},"
        "{\"path\":\"C:\\\\ok2.exe\",\"order\":9}]}}";
    WriteText(cfgPath, bad);
    mf::ConfigStore re;
    re.path = cfgPath;
    std::wstring rerr;
    Check(re.Load(&rerr), L"含坏条目的配置仍可载入（不整份失败）", rerr);
    Check(re.cfg.items.size() == 2, L"坏输入：空 path / 缺 path 的条目被丢弃",
          L"实际 " + std::to_wstring(re.cfg.items.size()) + L" 条");
    Check(re.cfg.items.size() == 2 && re.cfg.items[0].path == L"C:\\ok.exe" &&
              re.cfg.items[1].path == L"C:\\ok2.exe" && re.cfg.items[1].order == 1,
          L"坏输入：留下的条目重编号为 0,1");

    WriteText(cfgPath, "{\"schema\":2,\"folder\":{\"id\":\"g\",\"items\":\"nope\"}}");
    mf::ConfigStore re2;
    re2.path = cfgPath;
    std::wstring e2;
    Check(re2.Load(&e2), L"items 非数组：载入仍然成功");
    Check(!re2.cfg.hasItems, L"items 非数组：按「未配置」处理（不静默当空）");

    WriteText(cfgPath, "{ this is not json ");
    mf::ConfigStore re3;
    re3.path = cfgPath;
    std::wstring e3;
    Check(!re3.Load(&e3), L"坏 JSON：Load 返回 false（不静默当首次运行）");
  }

  fwprintf(stdout, L"b5-test-config done checks=%d fail=%d\n", g_checks, g_fails);
  return g_fails == 0 ? 0 : 2;
}
