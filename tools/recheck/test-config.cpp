#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "common/Log.h"
#include "config/ConfigStore.h"

using namespace mf;

namespace {

std::wstring CfgPath() { return ConfigStore::DefaultRoot() + L"\\folders.json"; }

void WriteBytes(const std::wstring& p, const std::vector<unsigned char>& b) {
  HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  DWORD w = 0;
  WriteFile(h, b.data(), (DWORD)b.size(), &w, nullptr);
  CloseHandle(h);
}

std::vector<unsigned char> B(const char* s) {
  return std::vector<unsigned char>(s, s + strlen(s));
}

void Case(const char* name, const std::vector<unsigned char>& bytes) {
  WriteBytes(CfgPath(), bytes);

  // 每次都用全新对象，避免沿用上一条数据（KI-012 同族要求）
  ConfigStore s;
  std::wstring err;
  bool ok = s.Load(&err);

  wchar_t buf[640]{};
  _snwprintf_s(buf, _TRUNCATE,
               L"CASE %-22S bytes=%zu → Load ok=%d schema=%d positions=%zu lastMonitor='%s' err='%s'",
               name, bytes.size(), ok ? 1 : 0, s.cfg.schema, s.cfg.positions.size(),
               s.cfg.lastMonitor.c_str(), err.c_str());
  Log::Info(buf);
  for (auto& [mon, p] : s.cfg.positions) {
    _snwprintf_s(buf, _TRUNCATE, L"     pos['%s'] = (%d,%d)", mon.c_str(), p.x, p.y);
    Log::Info(buf);
  }

  std::wstring serr;
  bool sok = s.Save(&serr);
  _snwprintf_s(buf, _TRUNCATE, L"     Save ok=%d err='%s'", sok ? 1 : 0, serr.c_str());
  Log::Info(buf);
  std::wstring aerr;
  bool aok = s.SaveAtomic(&aerr);
  _snwprintf_s(buf, _TRUNCATE, L"     SaveAtomic ok=%d err='%s'", aok ? 1 : 0, aerr.c_str());
  Log::Info(buf);
}

}  // namespace

int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);
  Log::Info(L"===== 复检夹具 test-config 开始 =====");
  Log::Info((L"配置路径 = " + CfgPath()).c_str());

  Case("missing(空文件)", {});
  Case("truncated-{,", B("{"));
  Case("root-array", B("[]"));
  Case("no-folder", B("{\"schema\":2}"));
  Case("nested-array-positions", B("{\"schema\":2,\"folder\":{\"positions\":[1,2]}}"));
  Case("xy-as-strings", B("{\"schema\":2,\"folder\":{\"positions\":{\"m\":{\"x\":\"1\",\"y\":\"2\"}}}}"));
  Case("schema-missing", B("{\"folder\":{\"positions\":{\"m\":{\"x\":7,\"y\":9}}}}"));
  Case("schema-1-legacy", B("{\"schema\":1,\"folder\":{\"positions\":{\"m\":{\"x\":7,\"y\":9}}}}"));
  Case("x-huge-1e300", B("{\"schema\":2,\"folder\":{\"positions\":{\"m\":{\"x\":1e300,\"y\":-1e300}}}}"));
  Case("x-overflow-1e999", B("{\"schema\":2,\"folder\":{\"positions\":{\"m\":{\"x\":1e999}}}}"));
  Case("x-nan-literal", B("{\"schema\":2,\"folder\":{\"positions\":{\"m\":{\"x\":NaN}}}}"));
  Case("trailing-garbage", B("{\"schema\":2,\"folder\":{}} trailing"));
  Case("dup-keys", B("{\"schema\":2,\"schema\":3,\"folder\":{\"positions\":{\"m\":{\"x\":1,\"y\":2}}}}"));
  Case("utf8-bom", [] {
    std::vector<unsigned char> v = {0xEF, 0xBB, 0xBF};
    auto r = B("{\"schema\":2,\"folder\":{\"name\":\"\xE7\xA8\x8B\xE5\xBA\x8F\",\"positions\":{\"m\":{\"x\":5,\"y\":6}}}}");
    v.insert(v.end(), r.begin(), r.end());
    return v;
  }());
  Case("utf16le-file", [] {
    std::string u8 = "{\"schema\":2,\"folder\":{}}";
    std::vector<unsigned char> v;
    for (char ch : u8) { v.push_back((unsigned char)ch); v.push_back(0); }
    return v;
  }());
  Case("bad-utf8-in-string", [] {
    std::vector<unsigned char> v = B("{\"schema\":2,\"folder\":{\"name\":\"");
    v.push_back(0xC3); v.push_back(0x28);          // 非法 UTF-8 序列
    auto r = B("\"}}");
    v.insert(v.end(), r.begin(), r.end());
    return v;
  }());
  Case("deep-nesting-200", [] {
    std::string s;
    for (int i = 0; i < 200; ++i) s += "[";
    for (int i = 0; i < 200; ++i) s += "]";
    return B(s.c_str());
  }());
  Case("empty-object", B("{}"));

  // 超限文件：>1 MiB（ReadFileText 的上限）
  {
    std::vector<unsigned char> big(2 * 1024 * 1024, ' ');
    const char* tail = "{\"schema\":2,\"folder\":{}}";
    for (size_t i = 0; i < strlen(tail); ++i) big[i] = (unsigned char)tail[i];
    Case("oversize-2MiB", big);
  }

  Log::Info(L"===== 复检夹具 test-config 结束（进程未崩溃即为一项结论）=====");
  Log::Shutdown();
  return 0;
}
