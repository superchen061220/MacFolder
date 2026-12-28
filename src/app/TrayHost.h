#pragma once
// MacFolder · app/TrayHost.h
// B1：托盘图标 + 最小菜单（退出先可用）。
// **B6（2026-10-21）补齐 6 项**（设计-v6 §7.10 / D6）：
//   显示全部 · 隐藏全部 · 新建文件夹 · 设置 · 关于 · 退出
//   —— 项与项序是**冻结清单**（A15/A24 按它判），别处不得再写一份文案。

#include <windows.h>
#include <shellapi.h>   // NOTIFYICONDATAW / Shell_NotifyIconW（WIN32_LEAN_AND_MEAN 会排除它）

#include <functional>
#include <string>
#include <vector>

namespace mf {

// 2026-11-01（KI-287）：产品图标的资源 id。
//   ⚠ 与 `assets/MacFolder.rc` 里的 `101 ICON "app.ico"` **必须一致** —— 两处各存一份是刻意的：
//     rc.exe 不吃 C++ 头，C++ 也不吃 .rc 里的 #define。`--test-app` 有一条断言直接
//     `LoadIconW(101)` 非空：忘了把 .rc 编进构建时它会立刻红（资源接线最容易"看着对但不生效"）。
constexpr int kAppIconResourceId = 101;

class TrayHost {
 public:
  // 返回 false 表示加托盘图标失败（不影响主流程，附录 C.2 红线 7 的精神）
  bool Create(HWND hwnd, UINT callbackMsg, HICON icon, std::wstring_view tip);
  bool Restore();

  void Remove();
  void ShowBalloon(std::wstring_view title, std::wstring_view text);
  bool created() const { return created_; }

  // 弹出菜单（point 为屏幕坐标，通常是鼠标位置）
  void ShowMenu(POINT pt, std::function<void(UINT)> onCommand);

  // B6：冻结清单（顺序即菜单顺序，**不含分隔线**）。夹具按它断言项数与项序。
  static const std::vector<std::wstring>& MenuLabels();

  static constexpr UINT kMenuShowAll = 1;
  static constexpr UINT kMenuHideAll = 2;
  static constexpr UINT kMenuNewFolder = 3;
  static constexpr UINT kMenuSettings = 4;
  static constexpr UINT kMenuAbout = 5;
  static constexpr UINT kMenuExit = 6;

 private:
  NOTIFYICONDATAW nid_{};
  bool created_ = false;
};

}  // namespace mf
