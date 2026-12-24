#include "ui/FolderWindow/SubmitSurface.h"

namespace mf::folder_detail {
void SubmitSurface::Release(HWND hwnd) {
  // 顺序不能反：先把旧对象选回 DC，再删位图与 DC（否则位图仍被选中 ⇒ 删除失败/泄漏）。
  if (dibDc && dibOld) { SelectObject(dibDc, dibOld); dibOld = nullptr; }
  if (dibBmp) { DeleteObject(dibBmp); dibBmp = nullptr; }
  if (dibDc) { DeleteDC(dibDc); dibDc = nullptr; }
  if (screenDc && hwnd) { ReleaseDC(hwnd, screenDc); }
  screenDc = nullptr;
  dibBits = nullptr;
  dibW = dibH = 0;
}

}  // namespace mf::folder_detail
