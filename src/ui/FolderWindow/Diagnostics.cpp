#include "ui/FolderWindow.h"

namespace mf {

// KI-187 探针诊断：可见玻璃区域内缩多少像素（= 圆角半径，物理像素）。
//   夹具需要它来避开四个圆角选点 —— 若夹具自己另写一份"DIP×dpi/96"，那就是两处各算一遍
//   （KI-102 纪律）。面板无效时返回 0。
int FolderWindow::PanelRadiusPxForTest() const {
  if (layout_.panel.right <= layout_.panel.left) return 0;
  return (int)LayoutEngine::ScaleDip(Renderer::kPanelRadiusDip, dpi_);
}

FolderWindow::HitTrace FolderWindow::HitTraceForTest(POINT ptScreen) const {
  HitTrace t = {rect(), GlassRect(), false, false, 0, RECT{}, 0};
  t.onGlass = panelShape_.contains(ptScreen);
  t.shapeActive = panelShape_.active;
  t.radPx = panelShape_.rx;
  t.box = panelShape_.box;
  t.k = panelShape_.k;
  return t;
}

FloatRect FolderWindow::GrowRectFForTest(double p, RECT from, RECT to) {
  return GrowRectF(p, from, to);
}

bool FolderWindow::hasBackdropForTest() {
  std::lock_guard<std::mutex> lk(backdropMu_);
  return backdropCur_ && !backdropCur_->empty() && backdropRect_.right > backdropRect_.left;
}

RECT FolderWindow::backdropRectForTest() {
  std::lock_guard<std::mutex> lk(backdropMu_);
  return backdropRect_;
}

void FolderWindow::ClearBackdropForTest() {
  std::lock_guard<std::mutex> lk(backdropMu_);
  backdropCur_.reset();
  backdropRect_ = RECT{};
  backdropSeq_ = 0;
}

// 夹具（P2-C）：取栈顶"移除引用"记录的 owned 备份路径（空串 = 栈顶不是 Remove）。
//   用途：模拟"备份后来也被外部删掉"——此时恢复必然失败，撤销**不能**整体放弃。
std::wstring FolderWindow::topRemoveBackupForTest() const {
  b5::UndoRecord rec;
  if (!undo_.Peek(&rec) || rec.kind != b5::UndoKind::Remove) return std::wstring();
  return rec.remove.ownedBackupPath;
}

}  // namespace mf
