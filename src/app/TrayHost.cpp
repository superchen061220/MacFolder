#include "app/TrayHost.h"

#include "common/Log.h"
#include "common/Util.h"

namespace mf {

const std::vector<std::wstring>& TrayHost::MenuLabels() {
  // B6 冻结清单（设计-v6 §7.10 / D6；v3 起补"关于"，FD-20）
  static const std::vector<std::wstring> kLabels = {
      L"显示全部", L"隐藏全部", L"新建文件夹", L"设置", L"关于", L"退出",
  };
  return kLabels;
}

bool TrayHost::Create(HWND hwnd, UINT callbackMsg, HICON icon, std::wstring_view tip) {
  nid_ = {};
  nid_.cbSize = sizeof(nid_);
  nid_.hWnd = hwnd;
  nid_.uID = 1;
  nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
  nid_.uCallbackMessage = callbackMsg;
  nid_.hIcon = icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
  if (tip.size() >= 128) tip = tip.substr(0, 127);
  wcsncpy_s(nid_.szTip, std::wstring(tip).c_str(), _TRUNCATE);
  nid_.uVersion = NOTIFYICON_VERSION_4;
  return Restore();
}

bool TrayHost::Restore() {
  if (!nid_.hWnd) return false;
  created_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
  if (!created_) {
    mf::Log::Error(std::wstring(L"TrayHost: NIM_ADD 失败 ") + mf::LastErrorText());
    return false;
  }
  if (!Shell_NotifyIconW(NIM_SETVERSION, &nid_))
    mf::Log::Warn(L"TrayHost: NIM_SETVERSION 失败");
  mf::Log::Info(L"TrayHost: 托盘图标已建立");
  return true;
}

void TrayHost::Remove() {
  if (created_) {
    Shell_NotifyIconW(NIM_DELETE, &nid_);
    created_ = false;
    mf::Log::Info(L"TrayHost: 托盘图标已移除");
  }
  nid_ = {};
}

void TrayHost::ShowBalloon(std::wstring_view title, std::wstring_view text) {
  if (!created_) return;
  NOTIFYICONDATAW n = nid_;
  n.uFlags |= NIF_INFO;
  wcsncpy_s(n.szInfoTitle, std::wstring(title).c_str(), _TRUNCATE);
  wcsncpy_s(n.szInfo, std::wstring(text).c_str(), _TRUNCATE);
  n.dwInfoFlags = NIIF_INFO;
  Shell_NotifyIconW(NIM_MODIFY, &n);
}

void TrayHost::ShowMenu(POINT pt, std::function<void(UINT)> onCommand) {
  if (!created_) return;
  HMENU menu = CreatePopupMenu();
  if (!menu) return;
  AppendMenuW(menu, MF_STRING, kMenuShowAll, MenuLabels()[0].c_str());
  AppendMenuW(menu, MF_STRING, kMenuHideAll, MenuLabels()[1].c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kMenuNewFolder, MenuLabels()[2].c_str());
  AppendMenuW(menu, MF_STRING, kMenuSettings, MenuLabels()[3].c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kMenuAbout, MenuLabels()[4].c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kMenuExit, MenuLabels()[5].c_str());

  // 关键：必须先 SetForegroundWindow，否则菜单点击外面不消失（已知 Win32 陷阱）
  SetForegroundWindow(nid_.hWnd);
  UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, nid_.hWnd, nullptr);
  DestroyMenu(menu);
  if (cmd && onCommand) onCommand(cmd);
}

}  // namespace mf
