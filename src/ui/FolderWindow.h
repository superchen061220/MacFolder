#pragma once
// MacFolder · ui/FolderWindow.h
// B1：空白圆角分层窗口（96×96 DIP）+ 钉底尝试 + 位置写入最小配置。
// 规格见设计-v4 §7.6：WS_POPUP + WS_EX_LAYERED|TOOLWINDOW|NOACTIVATE；不用 WS_EX_TRANSPARENT。
// B1 只画占位（纯色 + 圆角），真渲染归 B4；命中表先立起来供探针复用。

#include <windows.h>

#include <memory>
#include <vector>

#include "config/ConfigStore.h"

namespace mf {

class FolderWindow {
 public:
  // 96×96 DIP；DPI 由创建时的窗口 DPI 决定
  static constexpr int kDipSize = 96;

  bool Create(HINSTANCE hInst, int x, int y);
  void Destroy();

  HWND hwnd() const { return hwnd_; }
  bool visible() const { return show_; }

  // 位置持久化（positions 映射 + lastMonitor）
  void SavePosition(ConfigStore* store) const;
  void RestorePosition(const ConfigStore& store);

  // 命中测试：自绘命中表，不用子窗口（设计-v4 §7.6）
  bool HitTest(POINT ptScreen) const;

  // 供探针用：当前矩形（屏幕坐标）
  RECT rect() const;

 private:
  static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
  LRESULT OnMessage(UINT, WPARAM, LPARAM);

  void UpdateLayeredContent();
  void ApplyDpiForWindow();

  HWND hwnd_ = nullptr;
  HINSTANCE hInst_ = nullptr;
  bool show_ = false;
  UINT dpi_ = 96;
  std::vector<RECT> hitTable_;   // B1：单个 96×96 方块
  // 持续记录的最后位置（窗口销毁后 GetWindowRect 会返回 0,0，不可信）
  POINT lastPos_{0, 0};
  bool hasLastPos_ = false;
};

}  // namespace mf
