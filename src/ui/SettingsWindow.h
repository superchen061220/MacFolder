#pragma once
// MacFolder · ui/SettingsWindow.h
// B6b（2026-10-21）：设置面板（M3d）—— 设计-v6 §7.11 + UI-v8 §5/§5.1 的唯一实现。
//
// 职责边界（三条实现纪律，违反即返工）：
//   1. **不新增第二套存储**：面板只经 `ConfigStore` 读写（不碰注册表、不自建文件）；
//   2. **`glassStrength` 的单位换算分两层、各只有一处**：滑块 0–100 ↔ schema 0–1 在本层；
//      schema 0–1 → 折射参数（n / bezel）在 `Material::GlassParamsForStrength`（B7a-2 C，2026-10-22）。
//      任何一层都**不得**再写第二份 `n = 1.20 + s×0.60`。
//   3. **"写而不读"必须显式标注**：
//      `coexistWarn`（F20 缓议）、`portable`（F13 缓议）在界面上带提示文案，
//      代码里以 `kWriteOnlyHint` 标记 —— 禁止把"面板有这一行"读成"这一行已生效"（FD-10）。
//
// 本窗口**不上玻璃**（设计-v6 §7.11：避免玻璃叠玻璃 + 每帧多一次抓帧与效果链）：
//   B6b 只做"单层深色底板 + 自绘控件"，材质链与主题跟随分别归 B7a-2 / B7b。

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "config/ConfigStore.h"
#include "ui/LayoutEngine.h"

namespace mf {

enum class SettingField {
  None, Theme, GlassStrength, BackdropBlur, GlassOpacity, VeilStrength,
  Grid, WindowMode, CollapseAfterLaunch, Autostart, CoexistWarn, Portable, Hotkey
};

inline const wchar_t* SettingFieldName(SettingField field) {
  switch (field) {
    case SettingField::Theme: return L"theme";
    case SettingField::GlassStrength: return L"glassStrength";
    case SettingField::BackdropBlur: return L"backdropBlur";
    case SettingField::GlassOpacity: return L"glassOpacity";
    case SettingField::VeilStrength: return L"veilStrength";
    case SettingField::Grid: return L"grid";
    case SettingField::WindowMode: return L"windowMode";
    case SettingField::CollapseAfterLaunch: return L"collapseAfterLaunch";
    case SettingField::Autostart: return L"autostart";
    case SettingField::CoexistWarn: return L"coexistWarn";
    case SettingField::Portable: return L"portable";
    case SettingField::Hotkey: return L"hotkey";
    case SettingField::None: return L"";
  }
  return L"";
}

class SettingsWindow {
 public:
  // 行的种类（控件的**唯一**目录；测试按它逐行对照 UI-v8 §5.1 A 表）
  enum class Kind { Segment, Slider, Toggle, Hotkey, ReadOnly, Button, Stepper };
  enum RowId : int {
    kRowTheme = 0,
    kRowGlass,
    // G4（2026-10-23）：读屏随 DComp 恢复 ⇒ 模糊/不透明度/白纱三个 GPU 玻璃滑块上线。
    kRowBlur,
    kRowOpacity,
    kRowVeil,
    kRowGrid,
    kRowCustomGrid,
    kRowWindowMode,
    kRowCollapse,
    kRowHotkey,
    kRowAutostart,
    kRowCoexist,
    kRowDataDir,
    kRowPortable,
    kRowCount,
  };

  struct Deps {
    ConfigStore* store = nullptr;
    // 每次改动之后回调（main 负责 SaveAtomic + 热键/自启的副作用）。
    //   `what` 是字段名，便于日志与"改即落盘"的证据。
    //   **返回值 = 是否已成功落盘**（X-05，2026-12-22）：返回 false 时面板把内存值
    //   **回滚**到上次成功落盘的快照并重绘 —— 失败的内存值不许继续存活，否则之后任意一次
    //   落盘成功（移动挂件、改条目、退出保存）都会把它一并写进磁盘，与"重启后恢复原值"相反。
    std::function<bool(SettingField what)> onChanged;
    // 滑块拖动中的实时预览回调（不落盘、不计入落盘次数；松手提交仍走 onChanged）
    std::function<void(SettingField what)> onPreview;
    // 「打开目录」按钮（数据组）—— 依赖倒置：窗口不认识 Shell。
    std::function<void()> onOpenDataDir;
  };

  SettingsWindow() = default;
  ~SettingsWindow();
  SettingsWindow(const SettingsWindow&) = delete;
  SettingsWindow& operator=(const SettingsWindow&) = delete;

  bool Create(HINSTANCE hInst, Deps deps);
  void Destroy();

  HWND hwnd() const { return hwnd_; }
  bool visible() const { return visible_; }
  void RefreshTheme() { if (visible_) Paint(); }

  // 按 UI-v8 §5.1 B 定位并显示：
  //   anchor = 挂件**当前窗口矩形**（屏幕像素；展开/收起态都直接传它）
  //   work   = 挂件所属显示器的工作区（rcWork，含任务栏）
  void ShowAt(const RECT& anchor, const RECT& work, UINT dpi);
  void Hide();

  // ---- 结构与文案（A24 逐行对照的唯一真源；产品与夹具共用）----
  static const std::vector<std::wstring>& GroupTitles();   // 3 组
  static const std::vector<std::wstring>& RowLabels();     // 与 kRowCount 一致（导出/导入不渲染）
  static const std::vector<int>& RowGroups();              // 每行所属组
  static const std::vector<Kind>& RowKinds();
  // 该行是否属于"写而不读"（hint 文案见 RowHints）；用于证据与断言
  static bool RowIsWriteOnly(int row);
  static std::wstring RowHints(int row);

  // ---- 定位（纯函数，夹具与产品同一条实现）----
  //   规则（UI-v8 §5.1 B）：锚点右上角 → 右移 56、上移 96；
  //   越界先翻转到挂件左侧（左移 396+56）；仍越界则四边 clamp 收进 work。
  static RECT ComputeWindowRect(const RECT& anchor, int wPx, int hPx, const RECT& work);

  // ---- 值的读写（**产品与夹具同一条路径**；滑块换算只在这里）----
  int ValueOf(int row) const;              // Segment=下标 / Slider=0..100 / Toggle=0|1
  // 2026-11-01（KI-284）：`commit=false` 只改内存 + 重绘（拖动中的预览），
  //   落盘/副作用由 `EndSliderDrag()` 统一提交一次；`force=true` 用于"值没变也要提交"。
  bool SetValue(int row, int value, bool commit = true, bool force = false);  // 越界收窄；返回是否真的改变
  // 自定义网格步进（列 2–8 / 行 1–6），产品与夹具共用同一条路径。
  bool StepCustomGrid(int dCols, int dRows, bool commit = true);
  // 热键：产品"录制"按钮与夹具共用同一条解析/落盘路径（解析失败返回 false，原值不变）
  bool SetHotkeyText(const std::wstring& text);
  bool CommitRecordedHotkey(const std::wstring& text);
  bool recordingHotkey() const { return recording_; }
  // 行内可点的"子控件"命中（px 客户坐标）：返回 0=行本身（分段/开关/滑块轨道）、
  //   1=行尾按钮（录制 / 打开目录）。滑块按 x 直接换算。
  bool ClickAt(POINT ptClient);
  bool HandleKeyDown(UINT vk);   // 产品键盘路径（Esc / Tab / Space / Enter）

  // 夹具/证据：把面板**按当前值渲染**并存成 PNG（预乘 BGRA → 直通 alpha）。
  //   为什么不截屏：附录 C.2 红线①禁止产品写屏幕像素；这里渲的是自己的位图，
  //   与 `--test-render` 的"像素自证"同一路子，也避免依赖桌面会话。
  bool SavePngForTest(const std::wstring& path);
  // 左上角（圆角外侧）的 alpha：应接近 0，用于证明"圆角真的透明"
  int cornerAlphaForTest() const;

  // ---- 夹具用的读数（不参与产品决策）----
  int rowCountForTest() const { return kRowCount; }
  RECT rowRectForTest(int row) const;
  int windowWidthPxForTest() const { return widthPx_; }
  int windowHeightPxForTest() const { return heightPx_; }
  int changedCountForTest() const { return changedCount_; }
  // P2-B：`fValueRight` 当前是否已挂上"…"截断标志。DPI 变化会重建文本格式，
  //   重建后必须重设 trimming —— 这个读数就是那条断言的判据（见 .cpp 的 ReleaseText）。
  bool valueRightTrimmedForTest() const;
  // 2026-11-01（KI-284）：滑块的"按下 / 松开"是**产品交互入口**（`WndProc` 与夹具走同一条），
  //   提到 public 是为了让夹具能断言"拖动中不落盘、松手落一次"。
  //   ⚠ 不给它们加 `ForTest` 后缀：那是产品逻辑，不是测试专用的假实现（KI-273 的纪律）。
  void BeginSliderDrag(int row, int xClient);
  void EndSliderDrag();
  static constexpr UINT_PTR kPaintRetryTimerId = 0x5352;
#ifdef MF_WITH_PROBES
  void InjectBrushCreateFailOnceForTest() { injectBrushFailOnce_ = true; }
  void ResetRenderTargetForTest();
  void PaintForTest() { Paint(); }
  bool hasRenderTargetForTest() const;
  bool paintRetryScheduledForTest() const { return paintRetryScheduled_; }
  int paintCountForTest() const { return paintCount_; }
  bool pixelBgraForTest(int x, int y, uint8_t out[4]) const;
#endif

 private:
  void Layout();
  void Paint();
  void SchedulePaintRetry();
  void CancelPaintRetry();
  void UpdateLayered();
  bool HitRow(POINT ptClient, int* row) const;
  bool IsInteractiveControlPoint(int row, int xClient) const;
  bool IsSliderTrackX(int row, int xClient) const;
  void BeginWindowDrag(POINT ptScreen);
  void UpdateWindowDrag(POINT ptScreen);
  void EndWindowDrag();
  void ActivateRow(int row, int subX, bool commit = true);
  std::wstring SegmentText(int row) const;
  bool SetSegmentIndex(int row, int idx, bool commit = true);
  // X-05（2026-12-22）：提交一次落盘；失败则把内存 settings 回滚到 `committed_` 并重绘。
  //   返回落盘是否成功（调用方据此决定是否继续/记录）。
  bool CommitOrRollback(SettingField field);

  HWND hwnd_ = nullptr;
  HINSTANCE hInst_ = nullptr;
  Deps deps_;
  bool visible_ = false;
  bool dismissOnDeactivate_ = false;
  ULONGLONG shownAt_ = 0;
  UINT dpi_ = 96;

  int widthPx_ = 0;
  int heightPx_ = 0;
  std::vector<RECT> rowRects_;      // px（客户坐标）
  std::vector<RECT> groupRects_;    // 组标题矩形（px）
  RECT titleRect_{};

  int draggingRow_ = -1;
  bool winDragging_ = false;
  bool winDragMoved_ = false;
  POINT winDragStartScreen_{0, 0};
  POINT winDragStartPos_{0, 0};
  int focusRow_ = 0;
  int changedCount_ = 0;
  bool recording_ = false;   // 热键"录制"中：下一次按键被捕获（Esc 取消）
  bool customGridEditing_ = false;
  GridSpec customGrid_{4, 3};
  static constexpr int kMaxPaintRetries = 2;
  int paintRetryRemaining_ = kMaxPaintRetries;
  bool paintRetryScheduled_ = false;
#ifdef MF_WITH_PROBES
  bool injectBrushFailOnce_ = false;
  int paintCount_ = 0;
#endif
  // X-05：上次**成功落盘**的 settings 快照。Create 时初始化，每次提交成功后刷新；
  //   落盘失败时用它回滚内存值（面板显示与磁盘保持一致）。
  Settings committed_{};
  bool hasCommitted_ = false;

  // D2D/DWrite（本窗口独占；与 Renderer 的工厂互不相干）
  struct Impl;
  Impl* impl_ = nullptr;

  static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
};

}  // namespace mf
