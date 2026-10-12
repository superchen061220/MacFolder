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

    wchar_t buf[MAX_PATH * 2]{};
    if (SUCCEEDED(sl->GetPath(buf, (int)std::size(buf), nullptr, SLGP_UNCPRIORITY))) info.target = buf;
    if (SUCCEEDED(sl->GetArguments(buf, (int)std::size(buf)))) info.args = buf;
    if (SUCCEEDED(sl->GetWorkingDirectory(buf, (int)std::size(buf)))) info.workDir = buf;
    if (SUCCEEDED(sl->GetDescription(buf, (int)std::size(buf)))) info.desc = buf;
    int idx = 0;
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

bool ShortcutService::TargetExists(const ShortcutInfo& info) {
  if (info.target.empty()) return false;
  // 网络路径存在性探测可能卡 → PathFileExists 也可能慢；本批先直查，超时问题登记（见 B2 计划风险表）
  return FileExists(info.target);
}

}  // namespace mf
