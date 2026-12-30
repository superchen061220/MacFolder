#pragma once
#include <windows.h>

#include <cstdint>

namespace mf::folder_detail {
// ---- KI-187（2026-10-18）：展开态的"可见玻璃形状"判据 ----
//   一次性算好「面板 ∩ 窗口」的区域内缩留白（像素 + 圆角像素）；
//   之后每个点只做 RECT 判定 + 四个角的圆角判定（零分配、常数时间）。
struct PanelShape {
  bool active = false;   // 展开态且面板有效
  RECT box{};            // 屏幕坐标：面板 ∩ 窗口
  int rx = 0;            // 内缩留白（= 圆角半径，不含线宽）
  int k = 0;             // 圆角判定用的整值半径
  // ⚠ 本头文件在 windows.h（内含 min/max 宏）之后被包含，而 NOMINMAX 只是
  //   **不定义**那两个宏 —— 若某个翻译单元显式包含了 <algorithm>，宏会重新回来，
  //   于是 `(std::min)(a, (std::min)(b, c))` 里的内层 `(` 紧跟在标识符 min 之后会被
  //   当成**函数式宏调用**而展开成垃圾。写法上：**一个表达式里只出现一次 `(std::min)`**，
  //   嵌套处改用三元（实测：嵌套写法 C2672）。
  bool contains(POINT pt) const;
};

// 拖动态（缩放模式由图标块发起，固定模式由大面板空白区发起；拖动中不触发展开/收起）
struct DragState {
  bool active = false;
  bool moved = false;
  bool panelDrag = false;
  bool middleButton = false;
  POINT startScreen{0, 0};
  POINT startWin{0, 0};
  RECT startPanel{};
  double anchorCenterOffX = 0.0;
  double anchorCenterOffY = 0.0;
  int threshold = 4;
};

struct InternalDrag {
  bool active = false;
  int from = -1;
  uint64_t fromItemId = 0;
  bool hasItemId = false;
  POINT start{0, 0};
  POINT cursorScreen{0, 0};
  int threshold = 4;
  bool moved = false;
};

}  // namespace mf::folder_detail
