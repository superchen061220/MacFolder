#include "ui/FolderWindow/InteractionState.h"

namespace mf::folder_detail {
bool PanelShape::contains(POINT pt) const {
  if (!active) return false;
  // ⚠ KI-187（2026-10-18 用户最终口径）：**内部 = 整个面板矩形**，圆角不参与命中。
  //   下面那段 `k>0` 的圆角判定已失效（产品侧 k 恒为 0），保留代码只为兼容旧调用；
  //   切勿再把它接回去 —— 用户明确否掉了"圆角外算外部"。
  if (k <= 0) {
    return pt.x >= box.left && pt.x < box.right && pt.y >= box.top && pt.y < box.bottom;
  }
  if (pt.x < box.left || pt.x >= box.right || pt.y < box.top || pt.y >= box.bottom) return false;
  // 四个角的圆之外 ⇒ 不在玻璃上（等价于 Renderer 的 RoundedRect 填充）。
  //   中间十字带（离任一边都 ≥ k）恒在矩形内 ⇒ 一定在玻璃上。
  const int l = box.left, t = box.top, r = box.right, b = box.bottom;
  int cx = 0;
  int cy = 0;
  bool corner = true;
  if (pt.x < l + k) {
    cx = l + k;                 // 左角圆心 = 内边界
  } else if (pt.x >= r - k) {
    cx = r - k;
  } else {
    cx = pt.x;
    corner = false;
  }
  if (corner) {
    if (pt.y < t + k) {
      cy = t + k;
    } else if (pt.y >= b - k) {
      cy = b - k;
    } else {
      corner = false;
    }
  } else {
    cy = pt.y;
  }
  if (!corner) return true;
  const int dx = pt.x - cx;
  const int dy = pt.y - cy;
  return dx * dx + dy * dy <= k * k;
}

}  // namespace mf::folder_detail
