#pragma once
// MacFolder · ui/FolderWindow.h
// B1：空白圆角分层窗口（96×96 DIP）+ 钉底尝试 + 位置写入最小配置。
// B4 切片 3：接入 **LayoutEngine + Renderer** —— 窗口按包围盒真实改变尺寸、内容由渲染器出。
//
// 规格见设计-v4 §7.6：WS_POPUP + WS_EX_LAYERED|TOOLWINDOW|NOACTIVATE；不用 WS_EX_TRANSPARENT。
// 命中表自绘（不用子窗口）；"面板外点击收起"用 SetCapture（§7.6 允许的两条路之一）。
//
// 依赖方向刻意保持单向：FolderWindow **不认识**条目模型的细节 ——
// 图标由调用方通过 IconResolver 注入（B4 先手工喂真实图标，B6 再接配置层）。

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "config/ConfigStore.h"
#include "ui/LayoutEngine.h"
#include "ui/Renderer.h"

namespace mf {

class FolderWindow {
 public:
  // 96×96 DIP；DPI 由创建时的窗口 DPI 决定
  static constexpr int kDipSize = 96;

  // 图标解析器：条目路径 → 本地 PNG 路径（空串 = 取不到，渲染器画"缺图标"占位）
  using IconResolver = std::function<std::wstring(const std::wstring& entryPath)>;

  struct Item {
    std::wstring name;       // 显示名（渲染器负责两行末尾截断，D5）
    std::wstring entryPath;  // 条目路径（交给 IconResolver）
    bool missing = false;    // A7：失效条目（灰显 + 徽标）
  };

  bool Create(HINSTANCE hInst, int x, int y);
  void Destroy();

  HWND hwnd() const { return hwnd_; }
  bool visible() const { return show_; }

  // 位置持久化（positions 映射 + lastMonitor）
  void SavePosition(ConfigStore* store) const;
  void RestorePosition(const ConfigStore& store);

  // ---- B4 切片 3：网格 / 条目 / 展开收起 ----
  void SetIconResolver(IconResolver r) { iconResolver_ = std::move(r); }
  void SetGrid(GridSpec g);
  void SetItems(std::vector<Item> items);
  bool SetExpanded(bool on);   // 返回"状态是否改变"（false = 已是该状态）
  void ToggleExpand() { SetExpanded(!expanded_); }
  bool expanded() const { return expanded_; }
  bool SetPage(int page);      // 越界收窄；返回是否改变
  int page() const { return currentPage_; }
  int pageCount() const { return layout_.pageCount; }

  // 命中测试（设计-v4 §7.6：自绘命中表，不用子窗口）
  enum class HitPart { None, IconTile, Panel, Cell };
  HitPart HitTestPart(POINT ptScreen, int* cellIndex = nullptr) const;
  bool HitTest(POINT ptScreen) const;

  // 供探针用：当前矩形（屏幕坐标）
  RECT rect() const;

  // 立即按当前状态重排 + 重绘（探针 / 自检 / 任何不走消息循环的调用方）
  void RelayoutAndRedraw();

  // 渲染帧计数 —— **静止时必须为 0**（A3 验收项；切片 4 的 Animator 靠它自证零重绘）
  long long frameCount() const { return frames_; }
  // 当前布局（探针断言用）
  const LayoutResult& layout() const { return layout_; }

 private:
  static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
  LRESULT OnMessage(UINT, WPARAM, LPARAM);

  void UpdateLayeredContent();
  void ApplyDpiForWindow();
  void BuildHitTable();

  HWND hwnd_ = nullptr;
  HINSTANCE hInst_ = nullptr;
  bool show_ = false;
  UINT dpi_ = 96;

  // ---- B4 切片 3 状态 ----
  Renderer renderer_;
  GridSpec grid_{3, 3};
  std::vector<Item> items_;
  std::vector<RenderItem> renderItems_;   // 图标已解析（SetItems 时一次做完，帧内不解析）
  IconResolver iconResolver_;
  LayoutResult layout_{};
  bool expanded_ = false;
  int currentPage_ = 0;
  std::vector<RECT> hitTable_;   // 与 HitPart 对应：0=图标块，1=面板，其后=条目格
  long long frames_ = 0;

  // 持续记录的最后位置（窗口销毁后 GetWindowRect 会返回 0,0，不可信）
  POINT lastPos_{0, 0};
  bool hasLastPos_ = false;
};

}  // namespace mf
