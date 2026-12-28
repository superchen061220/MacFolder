// MacFolder · shell/ShortcutService.cpp
// B2′ 实现。坏链接不算错误路径：ok=false + hr 记录，调用方（F3/灰显）自己决定。

#include "shell/ShortcutService.h"

#include <shobjidl.h>
#include <shlguid.h>

#include "common/Log.h"
#include "common/Util.h"

namespace mf {

ShortcutInfo ShortcutService::Parse(const std::wstring& lnkPath) {
  ShortcutInfo info;
  info.path = lnkPath;
  double t0 = NowMs();

  IShellLinkW* sl = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl));
  if (FAILED(hr) || !sl) {
    info.hr = hr;
    info.ms = NowMs() - t0;
    return info;
  }
  IPersistFile* pf = nullptr;
  do {
    hr = sl->QueryInterface(IID_PPV_ARGS(&pf));
    if (FAILED(hr) || !pf) break;
    hr = pf->Load(lnkPath.c_str(), STGM_READ);
    if (FAILED(hr)) { info.hr = hr; break; }

    wchar_t buf[MAX_PATH * 2];
    buf[0] = L'\0';
    if (sl->GetPath(buf, (int)std::size(buf), nullptr, SLGP_UNCPRIORITY) == S_OK) info.target = buf;
    buf[0] = L'\0';
    if (SUCCEEDED(sl->GetArguments(buf, (int)std::size(buf)))) info.args = buf;
    buf[0] = L'\0';
    if (SUCCEEDED(sl->GetWorkingDirectory(buf, (int)std::size(buf)))) info.workDir = buf;
    buf[0] = L'\0';
    if (SUCCEEDED(sl->GetDescription(buf, (int)std::size(buf)))) info.desc = buf;
    int idx = 0;
    buf[0] = L'\0';
    if (SUCCEEDED(sl->GetIconLocation(buf, (int)std::size(buf), &idx))) {
      info.iconPath = buf;
      info.iconIndex = idx;
    }
    info.ok = true;
  } while (false);
  if (pf) pf->Release();
  sl->Release();
  info.ms = NowMs() - t0;
  if (!info.ok) Log::Warn(L"ShortcutService: 解析失败 " + HrText(info.hr) + L" — " + lnkPath);
  return info;
}

TargetCheck ShortcutService::CheckTarget(const ShortcutInfo& info) {
  TargetCheck c;
  c.hasPath = !info.target.empty();
  if (c.hasPath) {
    // 有路径：存在性就是判据（设计-v4 §7.3「GetFileAttributesW 失败 → 标记 missing」）
    // 注意：网络路径的存在性探测可能卡（本批先直查；B5 落 F3 时若实测卡顿再加超时上限）
    c.exists = FileExists(info.target);
    if (c.exists) {
      c.verdict = TargetVerdict::HasTarget;
      c.reason = L"目标存在";
    } else {
      c.verdict = TargetVerdict::TargetMissing;
      c.reason = L"有路径但路径不存在";
    }
    return c;
  }

  // 无路径：**绝不判失效**（KI-067）。改用"链接自身能否被 shell 解析"作为辅助证据：
  // PIDL-only 目标（控制面板项 / shell:AppsFolder / URL 快捷方式）解析得到空路径，
  // 但链接本身有效；把它当失效会让 F3 提示移除有效引用。
  c.verdict = TargetVerdict::NoPathUnknown;
  IShellItem* item = nullptr;
  if (SUCCEEDED(SHCreateItemFromParsingName(info.path.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
    c.shellResolvable = true;
    item->Release();
  }
  c.reason = c.shellResolvable ? L"无文件路径（PIDL-only 类目标），链接自身可解析 → 不判失效"
                               : L"无文件路径且链接自身不可解析 → 记录但不自动处理";
  return c;
}

}  // namespace mf
