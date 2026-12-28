#include "ui/FolderWindow.h"
#include "b5/UndoStack.h"

namespace mf {
// KI-187 探针诊断：可见玻璃区域内缩多少像素（= 圆角半径，物理像素）。
//   夹具需要它来避开四个圆角选点 —— 若夹具自己另写一份"DIP×dpi/96"，那就是两处各算一遍
//   （KI-102 纪律）。面板无效时返回 0。
#ifdef MF_WITH_PROBES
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
#endif

// 夹具（P2-C）：取栈顶"移除引用"记录的 owned 备份路径（空串 = 栈顶不是 Remove）。
//   用途：模拟"备份后来也被外部删掉"——此时恢复必然失败，撤销**不能**整体放弃。
#ifdef MF_WITH_PROBES
std::wstring FolderWindow::topRemoveBackupForTest() const {
  b5::UndoRecord rec;
  if (!undo_->Peek(&rec) || rec.kind != b5::UndoKind::Remove) return std::wstring();
  return rec.remove.ownedBackupPath;
}
#endif

// ---- D54（2026-10-16 用户：「让它每一帧都能平滑过渡」）：**逐帧原始样本**导出 ----
// 为什么必须导出**逐帧原始数据**，而不是继续用"平均间隔 / 最大间隔"两个汇总值：
//   D52 的教训已写进 known-issues §46 的更正段 —— 平均间隔 10ms 在"抖动节拍"与
//   "均匀节拍"下**都可能出现**，它区分不了两者；能区分的是**分布**。本轮新增的判别量
//   （探针侧算）全都得从逐帧序列来：发帧间隔的**长间隔占比 / 均值 / P90** 与相邻帧位移比。
//
//   ⚠⚠ 曾经想在这里记 `DwmGetCompositionTimingInfo().cRefresh`，用它的**差值**当"这一帧被
//     显示了几个刷新周期"（1 = 理想，≥2 = 一次可见的"顿"）。**实测证明那是假判据**：
//     门禁 0 的反向破坏（退回旧的 WM_TIMER 节拍）下它**恒为 1、断言全绿**。独立探针查明
//     原因（`tools/recheck/d54-composition-counter.cpp` + 证据 D54F-composition-counter-*.log）：
//     **cRefresh 是按需合成计数，不是 vblank 计数** —— 桌面静止 300ms 只涨 1、紧循环
//     DwmFlush×30（243ms）也只涨 1。⇒ 它只在"我们提交了新内容"时 +1，与上屏保持多久无关。
//     现改用**发帧间隔分布**（间隔 > 1.5 个刷新周期 ⇒ 上一张必然被显示了 ≥2 个周期）。
void FolderWindow::ResetFrameStats() {
  frameTotals_.framesInWindow = 0; frameTotals_.overBudgetFrames = 0; frameTotals_.maxFrameMs = 0.0;
  frameTotals_.sumFrameMs = 0.0; frameTotals_.sumIntervalMs = 0.0; frameTrace_.intervalCount = 0;
  frameTotals_.sumWorkMs = 0.0; frameTotals_.sumFlushMs = 0.0;
  frameTotals_.sumRenderMs = 0.0; frameTotals_.sumSubmitMs = 0.0;
  frameTotals_.sumPumpMs = 0.0; frameTotals_.sumIterMs = 0.0;
  // D54：逐帧样本也清。**两处都要清**（这里与 ResetFrameIntervalStats）：
  //   产品在 SetExpanded/SetPage 里两个都会调，而探针只调其中一个 ——
  //   只清一处会让样本跨动画串段，把上一段的尾巴算进本段（KI-166 同族夹具盲区）。
  frameTrace_.frameSampleCount = 0;
  frameTrace_.timerWakeDrives = 0;   // D54：节拍源计数同源清零（见 timerWakeDrivesForTest）
  frameTrace_.paintHandled = 0;      // KI-179（D56）：WM_PAINT 审计同源清零（见 paintHandledForTest）
  // D57：锁存项与上面同源清零（否则上一段的"中途重绘"会被算进本段）
  frameTrace_.paintDuringAnim = false;
  frameTrace_.paintProgressDuringAnim = -1.0;
  frameTrace_.lastPaintProgress = -1.0;
  frameTrace_.paintDuringAnimCount = 0;    // KI-288：两半同源清零（否则上一段的数会被算进本段）
  frameTrace_.paintSkippedDuringAnim = 0;
  animCanvasResizes_ = 0;       // KI-290：画布 resize 计数同源清零
}

long long FolderWindow::framesInWindow() const { return frameTotals_.framesInWindow; }

long long FolderWindow::overBudgetFrames() const { return frameTotals_.overBudgetFrames; }

double FolderWindow::maxFrameMs() const { return frameTotals_.maxFrameMs; }

double FolderWindow::avgFrameMs() const { return frameTotals_.framesInWindow > 0 ? frameTotals_.sumFrameMs / (double)frameTotals_.framesInWindow : 0.0; }

double FolderWindow::avgFrameIntervalMs() const { return frameTrace_.intervalCount > 0 ? frameTotals_.sumIntervalMs / (double)frameTrace_.intervalCount : 0.0; }

void FolderWindow::ResetFrameIntervalStats() {
  frameTrace_.maxFrameIntervalMs = 0.0;
  frameTrace_.prevFrameStartMs = 0.0;
  frameTrace_.hasPrevFrameStart = false;
  frameTrace_.frameSampleCount = 0;   // D54：逐帧样本与间隔统计同源，一起清（见 frameSample 说明）
}

double FolderWindow::maxFrameIntervalMs() const { return frameTrace_.maxFrameIntervalMs; }

int FolderWindow::frameSampleCount() const { return frameTrace_.frameSampleCount; }

FolderWindow::FrameSample FolderWindow::frameSample(int i) const {
  if (i < 0 || i >= frameTrace_.frameSampleCount) return FrameSample{0.0, 0.0};
  return frameTrace_.frameSamples[i];
}

// ---- D54：**节拍源**的可判定计数（比"抖动率"这种统计量更硬：与机器负载无关）----
//   语义：本段动画期间，"WM_TIMER 唤醒时动画仍在跑"的次数 = **节拍由定时器给了几次**。
//   · D54 之后（自走循环）：定时器只在**入口**点着一次，随后进入循环即摘表 ⇒ 计 **1**
//     （极端情况下队列里已合并了一条 ⇒ 至多 2）
//   · D54 之前（唤醒内按预算推 2 帧）：每次唤醒都算一次 ⇒ 一个 500ms 动画计 **20+**
//   ⚠ 为什么必须有这条"看机制"的判据：抖动率是**统计量**，安静机器上旧节拍有时只有 1~3 个
//     长间隔、甚至 0 个（门禁 0 实测：破坏版有一轮 0%）⇒ 单靠统计量会**间歇性失守**。
//     本条与统计量互补：它确定性地钉住"节拍不再由定时器逐步给"，统计量钉住"用户看到的效果"。
//   ⚠ D57（2026-10-21）起，点火源由 `SetTimer` 改为**自投消息**（`kAnimKickMsg`），
//     计数口径不变、仍是同一个字段 —— 两条路径都 ++，所以判据含义没漂：
//     正常 = 1（入口点着一次）；退回定时器逐步给节拍 = 20+ ⇒ "≤2"仍能抓住旧节拍回归。
#ifdef MF_WITH_PROBES
int FolderWindow::timerWakeDrivesForTest() const { return frameTrace_.timerWakeDrives; }
#endif

// ---- KI-179（D56 · D55 复检整改）：动画中途 WM_PAINT 的**进度审计** ----
// 为什么必须有（D55 复检实测）：D54 顺带修的"WM_PAINT 按当前进度重绘"**没有任何断言** ——
//   把该处改回恒按终态 1.0，三支门禁（237/90/68）**全绿**（known-issues §49 KI-179）。
// 为什么这样记才有判别力（照 KI-102 的纪律）：在 WM_PAINT 分支里，**同一个变量**既传给
//   `UpdateLayeredContent(...)` 又被记进 `frameTrace_.lastPaintProgress` ⇒ "改回恒 1.0"必然改变记账值。
//   若另算一份（例如照旧写 `anim_.progress()` 记帐、只把调用改成 1.0），断言就会**假绿**。
#ifdef MF_WITH_PROBES
int FolderWindow::paintHandledForTest() const { return frameTrace_.paintHandled; }


double FolderWindow::lastPaintProgressForTest() const { return frameTrace_.lastPaintProgress; }
#endif

// ---- D57：**锁存**"动画仍在跑时收到的那次 WM_PAINT" ----
//   为什么不是直接读 `lastPaintProgressForTest()`（本轮实测的夹具失配）：D57 之后帧循环
//   可能在**一次** `DispatchMessage` 里跑完整段动画，夹具"派发返回后再看 `animating()`"
//   必然已经是 false ⇒ 读不到中途值（KI-179 一度由绿转红）。锁存在处理的那一刻，
//   与"当时是否在跑"同源，不依赖派发粒度。
#ifdef MF_WITH_PROBES
bool FolderWindow::paintDuringAnimForTest() const { return frameTrace_.paintDuringAnim; }


double FolderWindow::paintProgressDuringAnimForTest() const { return frameTrace_.paintProgressDuringAnim; }
#endif

// ---- 2026-11-03（KI-288）：动画期 WM_PAINT **不再重绘** ----
// 为什么必须改（本轮读码 + 用户上报"打开动画强烈抖动"）：
//   `TickAnimation` 的 `SetWindowPos` 不带 `SWP_NOREDRAW` ⇒ 每帧让窗口失效；自走循环又逐帧
//   泵消息 ⇒ `WM_PAINT` 被派发 ⇒ 再跑一遍 `UpdateLayeredContent`（整帧渲染 + 一次 ULW 提交）。
//   这一遍的内容与 Tick 刚提交的那帧**完全相同**（progress 只在 Advance 里变），纯浪费；
//   更糟的是它发生在 `DwmFlush()` 之后、下一次 `Advance()` 采样之前 ⇒ **把采样相位往后推**
//   ⇒ 提交越过合成边界 ⇒ 该帧被显示两个刷新周期（这正是用户看到的抖动）。
//   ⇒ 分层窗 / DComp 窗的内容完全由我们提交，`WM_PAINT` 本来就不该出图：动画期只 `ValidateRect`。
// 判据（两个计数**必须相等**，且 ≥1）：动画期收到的 WM_PAINT 次数 == 被跳过（未重绘）的次数。
//   为什么用这对计数而不是一个"重绘次数"：单个计数写在跳过分支里**永远是 0**（死代码 = 假绿）；
//   写成"收到 / 跳过"两半，谁把 `UpdateLayeredContent` 挪回跳过之前、或删掉那个 return，
//   两半就对不上（收到 > 跳过）⇒ 断言必红。这是 KI-102 的纪律：记账点必须在被测行为的同一侧。
#ifdef MF_WITH_PROBES
int FolderWindow::paintDuringAnimCountForTest() const { return frameTrace_.paintDuringAnimCount; }


int FolderWindow::paintSkippedDuringAnimForTest() const { return frameTrace_.paintSkippedDuringAnim; }
#endif
}  // namespace mf
