#pragma once
// MacFolder · app/TrayHost.h
// B1：托盘图标 + 最小菜单（退出先可用）。完整 6 项归 B6（设计-v4 §7.10）。

#include <windows.h>
#include <shellapi.h>   // NOTIFYICONDATAW / Shell_NotifyIconW（WIN32_LEAN_AND_MEAN 会排除它）

#include <functional>
#include <string>

namespace mf {

class TrayHost {
 public:
  // 返回 false 表示加托盘图标失败（不影响主流程，附录 C.2 红线 7 的精神）
  bool Create(HWND hwnd, UINT callbackMsg, HICON icon, std::wstring_view tip);

  void Remove();
  void ShowBalloon(std::wstring_view title, std::wstring_view text);

  // 弹出菜单（point 为屏幕坐标，通常是鼠标位置）
  void ShowMenu(POINT pt, std::function<void(UINT)> onCommand);

  static constexpr UINT kMenuExit = 1;
  static constexpr UINT kMenuShowAll = 2;
  static constexpr UINT kMenuHideAll = 3;

 private:
  NOTIFYICONDATAW nid_{};
  bool created_ = false;
};

}  // namespace mf
