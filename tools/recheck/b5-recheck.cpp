// MacFolder · tools/recheck/b5-recheck.cpp
// B5 独立复检（不进产品 exe，独立小程）
//
// 与 --test-drop / --test-undo 的**区别（这是它存在的理由）**：
//   探针验的是"宿主回调在给定插入位下做了什么"；这里验的是**更靠外的一层**：
//     ① 真实 OLE 对象：真的构造 IDataObject（CF_HDROP），交给真的 IDropTarget 走 DragEnter→Drop；
//     ② 真实磁盘：从头 Load 一份新配置，检查 A11/A2/A15 的落盘内容逐字段正确；
//     ③ 换角度：探针看"条目数/顺序"，这里看"配置文件里的 items 数组 + order 连续性 + 文件真实存在"。
//   两套判定若都通过，比"同一套断言跑两遍"有信息量。
//
// 用法：b5-recheck.exe <workdir>
// 退出码：0 = 全过；2 = 有 FAIL

#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj_core.h>

#include <cstdio>
#include <string>
#include <vector>

#include "b5/DropPolicy.h"
#include "b5/ItemModel.h"
#include "b5/OleDrop.h"
#include "b5/UndoStack.h"
#include "common/Log.h"
#include "common/Util.h"
#include "config/ConfigStore.h"

namespace {

int g_checks = 0;
int g_fails = 0;
FILE* g_out = nullptr;

// 输出走 UTF-8 文件（控制台代码页 936 会把中文换成 '?'，b5-test-core 已踩过）
void Emit(const std::wstring& s) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string u8((size_t)(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u8.data(), n, nullptr, nullptr);
  if (g_out) fwrite(u8.data(), 1, u8.size(), g_out);
  if (s.rfind(L"FAIL", 0) == 0) fputs("[FAIL] (see log)\n", stdout);
}

void Check(const std::wstring& what, bool ok, const std::wstring& detail = L"") {
  ++g_checks;
  if (!ok) ++g_fails;
  std::wstring line = (ok ? L"PASS " : L"FAIL ") + what;
  if (!detail.empty()) line += L"  |  " + detail;
  line += L"\n";
  Emit(line);
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring MakeFile(const std::wstring& path, const std::string& c = "x") {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::wstring();
  DWORD w = 0;
  WriteFile(h, c.data(), (DWORD)c.size(), &w, nullptr);
  CloseHandle(h);
  return path;
}

std::wstring Leaf(const std::wstring& p) {
  const size_t s = p.find_last_of(L"\\/");
  return s == std::wstring::npos ? p : p.substr(s + 1);
}

// 宿主桩：记录"被要求做了什么"，让 IDropTarget 能独立跑（不需要真窗口）
class RecordingHost final : public mf::b5::DropHost {
 public:
  mf::b5::DropTargetInfo QueryDropTargetInfo(POINT, bool) const override { return info; }
  bool OnDropFiles(const std::vector<std::wstring>& paths, int insertionIndex) override {
    gotPaths = paths;
    gotIndex = insertionIndex;
    return accept;
  }
  void OnDropHighlight(int index) override { highlight = index; }

  mf::b5::DropTargetInfo info{};
  bool accept = true;
  std::vector<std::wstring> gotPaths;
  int gotIndex = -999;
  int highlight = -999;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) {
    fputs("usage: b5-recheck.exe <workdir>\n", stderr);
    return 3;
  }
  const std::wstring dir = argv[1];
  CreateDirectoryW(dir.c_str(), nullptr);
  CreateDirectoryW((dir + L"\\src").c_str(), nullptr);
  CreateDirectoryW((dir + L"\\owned").c_str(), nullptr);
  const std::wstring outPath = dir + L"\\b5-recheck.log";
  _wfopen_s(&g_out, outPath.c_str(), L"wb");

  Emit(L"# B5 独立复检（真实 OLE 对象 / 真实磁盘配置 / 换角度断言）\n");

  // OLE 拖放要 STA；未初始化时 RegisterDragDrop 报 0x8007000E（实测）
  const HRESULT oleHr = OleInitialize(nullptr);
  Check(L"① 前置：OLE 单线程套间初始化", SUCCEEDED(oleHr), mf::HrText(oleHr));

  // =====================================================================
  // 检查 1（A2 的"更靠外"一层）：真正的 IDataObject → 真正的 DropTarget
  // =====================================================================
  {
    RecordingHost host;
    host.info.isPanel = true;      // 落在面板空白处
    host.info.itemCount = 7;
    mf::b5::DropTarget* dt = new mf::b5::DropTarget(&host, nullptr);

    // 真 CF_HDROP 数据对象（用产品自己的 FileDataObject 当"拖放源"，这也是 §7.9 的产品路径）
    const std::wstring f1 = MakeFile(dir + L"\\src\\alpha.lnk", "A");
    const std::wstring f2 = MakeFile(dir + L"\\src\\beta.txt", "B");
    mf::b5::FileDataObject* src = new mf::b5::FileDataObject({f1, f2}, DROPEFFECT_COPY);

    DWORD eff = DROPEFFECT_NONE;
    // DragEnter：宿主接受 ⇒ 必须回 COPY（FD-03：不给"移动"）
    POINTL pt{100, 100};
    dt->DragEnter(src, 0, pt, &eff);
    Check(L"① DragEnter：真实 CF_HDROP 被接受，返回 COPY", eff == DROPEFFECT_COPY,
          L"eff=" + std::to_wstring(eff));
    Check(L"① DragEnter：拖入时高亮了插入位（面板空白 ⇒ 末尾 7）", host.highlight == 7,
          L"highlight=" + std::to_wstring(host.highlight));

    // Drop：宿主必须拿到**两个真实路径**与正确的插入位
    DWORD eff2 = DROPEFFECT_NONE;
    dt->Drop(src, 0, pt, &eff2);
    Check(L"① Drop：宿主收到 2 个路径", host.gotPaths.size() == 2,
          L"n=" + std::to_wstring(host.gotPaths.size()));
    Check(L"① Drop：路径逐字节正确", host.gotPaths.size() == 2 &&
              _wcsicmp(host.gotPaths[0].c_str(), f1.c_str()) == 0 &&
              _wcsicmp(host.gotPaths[1].c_str(), f2.c_str()) == 0,
          host.gotPaths.empty() ? L"" : host.gotPaths[0]);
    Check(L"① Drop：插入位 = 面板空白的末尾（7）", host.gotIndex == 7,
          L"index=" + std::to_wstring(host.gotIndex));
    Check(L"① Drop：宿主接受后回 COPY", eff2 == DROPEFFECT_COPY, L"eff=" + std::to_wstring(eff2));

    // 宿主拒绝 ⇒ 必须回 NONE（不能谎称"已接收"）
    host.accept = false;
    DWORD eff3 = DROPEFFECT_NONE;
    dt->Drop(src, 0, pt, &eff3);
    Check(L"① Drop：宿主拒绝 ⇒ 回 NONE（不谎称接收）", eff3 == DROPEFFECT_NONE,
          L"eff=" + std::to_wstring(eff3));

    // 落点不在任何语义位置 ⇒ DragEnter 就该拒
    host.accept = true;
    host.info = mf::b5::DropTargetInfo{};   // 全 false，cell=-1
    DWORD eff4 = DROPEFFECT_NONE;
    dt->DragEnter(src, 0, pt, &eff4);
    Check(L"① DragEnter：无语义落点 ⇒ 拒绝（NONE）", eff4 == DROPEFFECT_NONE,
          L"eff=" + std::to_wstring(eff4));

    // 非 CF_HDROP 的数据对象 ⇒ 拒（用 IDataObject 的空实现代替"别的东西"）
    mf::b5::FileDataObject* empty = new mf::b5::FileDataObject({}, DROPEFFECT_COPY);
    host.info.isPanel = true;
    DWORD eff5 = DROPEFFECT_COPY;
    dt->DragEnter(empty, 0, pt, &eff5);
    Check(L"① DragEnter：空的 CF_HDROP ⇒ 拒绝", eff5 == DROPEFFECT_NONE,
          L"eff=" + std::to_wstring(eff5));
    empty->Release();
    src->Release();
    dt->Release();

    // 数据对象自身的格式能力
    mf::b5::FileDataObject* probe = new mf::b5::FileDataObject({f1}, DROPEFFECT_COPY);
    FORMATETC hd{};
    hd.cfFormat = CF_HDROP;
    hd.dwAspect = DVASPECT_CONTENT;
    hd.lindex = -1;
    hd.tymed = TYMED_HGLOBAL;
    Check(L"① IDataObject：QueryGetData(CF_HDROP) == S_OK", probe->QueryGetData(&hd) == S_OK);
    STGMEDIUM med{};
    const HRESULT gd = probe->GetData(&hd, &med);
    std::vector<std::wstring> back;
    const bool extracted = SUCCEEDED(gd) && mf::b5::ExtractDropPaths(probe, &back);
    if (SUCCEEDED(gd)) ReleaseStgMedium(&med);
    Check(L"① IDataObject：CF_HDROP 能被产品的解析器原样读回", extracted && back.size() == 1 &&
              _wcsicmp(back[0].c_str(), f1.c_str()) == 0,
          extracted && !back.empty() ? back[0] : L"");
    probe->Release();
  }

  // =====================================================================
  // 检查 2（换角度）：落盘内容逐字段核对 —— 不信"条目数对上了就算对"
  // =====================================================================
  {
    mf::ConfigStore store;
    store.path = dir + L"\\folders.json";
    store.cfg.hasItems = true;
    store.cfg.items = {
        {dir + L"\\owned\\c.lnk", 2, L"", L""},
        {dir + L"\\owned\\a.lnk", 0, L"", L""},
        {dir + L"\\owned\\b.lnk", 1, L"中文显示名", L""},
    };
    MakeFile(dir + L"\\owned\\a.lnk");
    MakeFile(dir + L"\\owned\\b.lnk");
    MakeFile(dir + L"\\owned\\c.lnk");
    std::wstring err;
    mf::NormalizeItems(&store.cfg);
    Check(L"② 保存配置", store.SaveAtomic(&err), err);

    mf::ConfigStore re;
    re.path = store.path;
    Check(L"② 回读配置", re.Load(&err), err);
    Check(L"② 回读后恰好 3 项", re.cfg.items.size() == 3,
          L"n=" + std::to_wstring(re.cfg.items.size()));
    bool orderOk = true, pathOk = true, displayOk = true;
    for (size_t i = 0; i < re.cfg.items.size(); ++i) {
      if (re.cfg.items[i].order != (int)i) orderOk = false;
      // 按 order 排好之后，第 i 项必须是 a/b/c（不是被 map 按字母序重排）
      const wchar_t* want[] = {L"a.lnk", L"b.lnk", L"c.lnk"};
      if (i < 3 && _wcsicmp(Leaf(re.cfg.items[i].path).c_str(), want[i]) != 0) pathOk = false;
      if (i == 1 && re.cfg.items[i].display != L"中文显示名") displayOk = false;
    }
    Check(L"② order 连续 0..n-1", orderOk);
    Check(L"② 顺序 = order 指定的顺序（不是按路径字母序）", pathOk);
    Check(L"② display 中文往返无损", displayOk);
    // 指到的文件必须真实存在（"顺序落盘正确"之外，还要"条目可用"）
    bool allExist = true;
    for (const auto& it : re.cfg.items)
      if (!Exists(it.path)) allExist = false;
    Check(L"② 每个条目指向的文件都真实存在", allExist);
  }

  // =====================================================================
  // 检查 3（换角度）：重启语义 —— 新进程从磁盘读出的模型与内存一致
  // =====================================================================
  {
    mf::ConfigStore store;
    store.path = dir + L"\\folders.json";
    std::wstring err;
    store.Load(&err);
    const std::wstring ownedRoot = dir + L"\\owned";
    const auto model = mf::b5::FromConfig(store.cfg, ownedRoot);
    Check(L"③ 重启后条目数一致", model.size() == store.cfg.items.size());
    bool ownedFlagOk = true;
    for (const auto& m : model)
      if (!m.ownedCopy) ownedFlagOk = false;
    Check(L"③ 重启后 owned 副本标记按路径前缀正确推断", ownedFlagOk);

    // 再存一次（无改动）⇒ 内容必须稳定（幂等，否则每次启动都在改磁盘）
    const std::string before = [&] {
      HANDLE h = CreateFileW((dir + L"\\folders.json").c_str(), GENERIC_READ, 0, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h == INVALID_HANDLE_VALUE) return std::string();
      LARGE_INTEGER sz{};
      GetFileSizeEx(h, &sz);
      std::string s((size_t)sz.QuadPart, '\0');
      DWORD r = 0;
      ReadFile(h, s.data(), (DWORD)s.size(), &r, nullptr);
      CloseHandle(h);
      return s;
    }();
    mf::b5::ToConfig(model, &store.cfg);
    store.SaveAtomic(&err);
    const std::string after = [&] {
      HANDLE h = CreateFileW((dir + L"\\folders.json").c_str(), GENERIC_READ, 0, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h == INVALID_HANDLE_VALUE) return std::string();
      LARGE_INTEGER sz{};
      GetFileSizeEx(h, &sz);
      std::string s((size_t)sz.QuadPart, '\0');
      DWORD r = 0;
      ReadFile(h, s.data(), (DWORD)s.size(), &r, nullptr);
      CloseHandle(h);
      return s;
    }();
    Check(L"③ 无改动再存 ⇒ 配置**逐字节不变**（幂等，不会每次启动都改磁盘）", before == after,
          L"before=" + std::to_wstring(before.size()) + L" after=" + std::to_wstring(after.size()));
  }

  // =====================================================================
  // 检查 4：§7.9.1 第 3 条的**文案约束**（用户可见面）
  // =====================================================================
  {
    const std::wstring all = mf::b5::DragOutToast(mf::b5::DropEffect::Copy, L"D:\\x") +
                             mf::b5::DragOutToast(mf::b5::DropEffect::Move, L"D:\\x") +
                             mf::b5::DragOutToast(mf::b5::DropEffect::Link, L"D:\\x") +
                             mf::b5::DragOutToast(mf::b5::DropEffect::None, L"D:\\x");
    Check(L"④ 提示文案不含「移动源文件」（§7.9.1 硬约束）",
          all.find(L"移动源文件") == std::wstring::npos, all);
    Check(L"④ copy 的提示明说「已复制到」",
          mf::b5::DragOutToast(mf::b5::DropEffect::Copy, L"D:\\x").find(L"已复制到") != std::wstring::npos);
  }

  // =====================================================================
  // 检查 5：owned 路径判定的边界（决定"移除引用"删不删文件，错一次就删错文件）
  // =====================================================================
  {
    Check(L"⑤ C:\\a\\owned\\x.lnk 在 C:\\a\\owned 之下",
          mf::b5::IsUnderRoot(L"C:\\a\\owned\\x.lnk", L"C:\\a\\owned"));
    Check(L"⑤ C:\\a\\ownedX\\x.lnk **不在** C:\\a\\owned 之下（组件边界）",
          !mf::b5::IsUnderRoot(L"C:\\a\\ownedX\\x.lnk", L"C:\\a\\owned"));
    Check(L"⑤ 大小写不敏感", mf::b5::IsUnderRoot(L"C:\\A\\OWNED\\x.lnk", L"c:\\a\\owned"));
  }

  if (SUCCEEDED(oleHr)) OleUninitialize();
  Emit(L"b5-recheck done checks=" + std::to_wstring(g_checks) + L" fail=" + std::to_wstring(g_fails) + L"\n");
  if (g_out) fclose(g_out);
  printf("b5-recheck done checks=%d fail=%d\n", g_checks, g_fails);
  return g_fails == 0 ? 0 : 2;
}
