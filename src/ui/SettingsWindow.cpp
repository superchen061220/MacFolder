#include "ui/SettingsWindow.h"
#include "ui/Renderer.h"

#include <d2d1_1.h>
#include <windowsx.h>   // GET_X_LPARAM / GET_Y_LPARAM
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

#include "common/Hotkey.h"
#include "common/Log.h"
#include "common/Util.h"

using Microsoft::WRL::ComPtr;

namespace mf {
namespace {

// ---- 尺寸（DIP，唯一真源 = UI-v8 §5 / §5.1）----
constexpr float kW = 396.0f;      // 面板宽
constexpr float kPadL = 18.0f;
constexpr float kPadR = 18.0f;
constexpr float kPadT = 18.0f;
constexpr float kPadB = 14.0f;
constexpr float kTitleH = 26.0f;
constexpr float kGroupH = 22.0f;
constexpr float kRowH = 38.0f;
constexpr float kGroupGap = 10.0f;
constexpr float kRadius = 26.0f;   // 圆角

constexpr float kTitleDip = 13.5f;
constexpr float kGroupDip = 13.5f;
constexpr float kLabelDip = 12.5f;
constexpr float kHintDip = 10.5f;
constexpr float kValueDip = 12.0f;

// 控件几何（DIP）
constexpr float kSegW = 168.0f;    // 2/3/4 段均分
constexpr float kSegH = 24.0f;
constexpr float kStepperGap = 8.0f;
constexpr float kStepperCapW = (kSegW - kStepperGap) / 2.0f;  // 80 DIP × 2
constexpr float kStepperBtnW = 22.0f;
constexpr float kToggleW = 40.0f;
constexpr float kToggleH = 23.0f;
constexpr float kSliderW = 150.0f;
constexpr float kSliderH = 6.0f;
constexpr float kBtnW = 62.0f;
constexpr float kBtnH = 23.0f;



float ScaleOf(UINT dpi) { return (float)dpi / 96.0f; }

}  // namespace

struct SettingsWindow::Impl {
  SharedD2DFactory d2d;
  ComPtr<IDWriteFactory> dw;
  ComPtr<ID2D1DCRenderTarget> rt;
  ComPtr<ID2D1SolidColorBrush> brush;
  ComPtr<IDWriteTextFormat> fTitle, fGroup, fLabel, fHint, fValue, fValueRight, fSeg, fSegSel;
  ComPtr<IDWriteInlineObject> ellipsis;
  // P2-B：`ellipsis` 已经设到**哪一个**文本格式上（IDWriteTextFormat 没有 trimming 的
  //   getter，只能自己记）。判据用指针相等而不是 bool：DPI 变化会重建 fValueRight，
  //   指针不同 ⇒ 必须重设。漏了这一步，长路径就从"…"退化成硬截断。
  IDWriteTextFormat* trimmedFormat = nullptr;

  // 逐帧位图（layered window）
  HDC memDC = nullptr;
  HBITMAP bmp = nullptr;
  HGDIOBJ oldBmp = nullptr;   // bmp 进 DC 前的旧对象：删除前必须先选回
  void* bits = nullptr;
  int bmpW = 0;
  int bmpH = 0;

  bool EnsureFormat(ComPtr<IDWriteTextFormat>* slot, float dip, UINT dpi,
                    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (slot->Get()) return true;
    ComPtr<IDWriteTextFormat> f;
    HRESULT hr = dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      dip * ScaleOf(dpi), L"zh-CN", f.GetAddressOf());
    if (FAILED(hr)) return false;
    f->SetTextAlignment(align);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    *slot = f;
    return true;
  }

  void ReleaseText() {
    fTitle.Reset();
    fGroup.Reset();
    fLabel.Reset();
    fHint.Reset();
    fValue.Reset();
    fValueRight.Reset();
    fSeg.Reset();
    fSegSel.Reset();
    // ⚠ 2026-11-30（P2-B）：ellipsis 必须跟着一起重置。它由 `fValueRight` 创建、
    //   生命周期受 `fValueRight` 约束；而绘制端只在 `if (!ellipsis)` 里创建并
    //   SetTrimming（Paint 的 778 行）—— 旧的还活着就整块跳过 ⇒ DPI 变化重建
    //   `fValueRight` 后，新格式**永远拿不到 trimming**，长路径从"…"退化成硬截断。
    ellipsis.Reset();
    // ① ellipsis 由 fValueRight 创建、会持有它的引用 ⇒ 不重置就留着一份旧格式不释放；
    // ② trimmedFormat 必须清空：旧格式释放后地址可能被新对象复用，指针比较会假相等。
    trimmedFormat = nullptr;
  }
};

// ---------------------------------------------------------------------------
// 结构：3 组 / kRowCount 行（D77c 起"背景模糊/不透明度/白纱"三行**都在默认路径生效**；
//   "导出/导入"仍按 F12 缓议不渲染）
// ---------------------------------------------------------------------------
const std::vector<std::wstring>& SettingsWindow::GroupTitles() {
  static const std::vector<std::wstring> k = {L"外观", L"行为", L"数据"};
  return k;
}

const std::vector<std::wstring>& SettingsWindow::RowLabels() {
  // 顺序 = 设计-v6 §7.11 / UI-v8 §5.1 A 表（**冻结**，A24 按它逐行对照）
  static const std::vector<std::wstring> k = {
      L"主题",         // 0 外观
      L"折射强度",     // 1
      L"背景模糊",     // 2  G4：--dcomp 模式生效
      L"玻璃不透明度", // 3  G4
      L"白纱",         // 4  G4
      L"默认网格容量", // 5 行为
      L"自定义网格",   // 6
      L"窗口模式",     // 7
      L"启动后收起",   // 8
      L"全局热键",     // 9
      L"开机自启",     // 10
      L"同类工具共存提示",  // 11
      L"数据目录",     // 12 数据
      L"便携模式",     // 13
  };
  return k;
}

const std::vector<int>& SettingsWindow::RowGroups() {
  static const std::vector<int> k = {0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2};
  return k;
}

const std::vector<SettingsWindow::Kind>& SettingsWindow::RowKinds() {
  static const std::vector<Kind> k = {
      Kind::Segment, Kind::Slider, Kind::Slider, Kind::Slider, Kind::Slider,
      Kind::Segment, Kind::Stepper, Kind::Segment, Kind::Toggle, Kind::Hotkey, Kind::Toggle,
      Kind::Toggle, Kind::ReadOnly, Kind::Toggle,
  };
  return k;
}

bool SettingsWindow::RowIsWriteOnly(int row) {
  // "写而不读"两处（设计-v6 §7.11 纪律 3）——**必须**在界面上显式标注，禁止读成"已生效"。
  //   ⚠ 2026-10-23（D67）：`kRowGlass` 从此**不在此列** —— 它早就在生效
  //     （`main.cpp` 调 `SetGlassStrength`，渲染器经 `theme::LookForStrength` 换算透镜），
  //     面板上那句"写而不读 · 待 B7a-2"是**过期标注**（旧提示把已生效项说成没接）。
  //   ⚠ 2026-10-24（B7b-1）：`kRowTheme` 同样出列 —— `settings.theme` 已由
  //     `FolderWindow::SetThemeMode` 消费（浅/深/auto），面板提示同步改掉。
  //     **只剩两处**：同类工具共存提示（F20 缓议）、便携模式（F13 缓议）。
  return row == kRowCoexist || row == kRowPortable;
}

std::wstring SettingsWindow::RowHints(int row) {
  switch (row) {
    case kRowTheme: return L"浅色 / 深色 / 跟随系统";
    case kRowGlass: return L"边缘折射带强度";
    // D77c（2026-10-26）：三个滑块**都已在默认（ULW）路径生效**，原来的
    //   「仅 --dcomp 模式生效」是 D74 时代的实情（无背板 ⇒ 只有一个旋钮），现在过期了。
    case kRowBlur: return L"背景磨砂强度，展开时生效（0 = 清晰透过）";
    case kRowOpacity: return L"玻璃体不透明度，越低越透";
    case kRowVeil: return L"顶部白纱强度，0 = 无白雾";
    case kRowCoexist: return L"写而不读 · F20 缓议";
    case kRowPortable: return L"写而不读 · F13 缓议";
    case kRowGrid: return L"预设或自定义列×行，修改后平滑缩放";
    case kRowCustomGrid: return L"自由调节列数（2–8）与行数（1–6）";
    case kRowWindowMode: return L"缩放（小图标展开）或固定大窗口常驻桌面";
    // C-1（2026-12-10）：修前无 `case kRowCollapse` ⇒ 落到 `default` 返回空串，
    //   「启动后收起」是唯一有行为语义却无提示的开关行。
    case kRowCollapse: return L"启动后自动收起为桌面块，不留在屏幕上";
    case kRowAutostart: return L"默认关，开启需单独同意";
    case kRowHotkey: return L"点击「录制」后按一次组合键";
    default: return L"";
  }
}

// ---------------------------------------------------------------------------
// 定位（纯函数）
// ---------------------------------------------------------------------------
RECT SettingsWindow::ComputeWindowRect(const RECT& anchor, int wPx, int hPx, const RECT& work) {
  // §5.1 B：锚点右上角 → 右移 56、上移 96
  RECT r{};
  r.left = anchor.right + 56;
  r.top = anchor.top - 96;
  r.right = r.left + wPx;
  r.bottom = r.top + hPx;

  auto inside = [&work](const RECT& x) {
    return x.left >= work.left && x.top >= work.top && x.right <= work.right &&
           x.bottom <= work.bottom;
  };
  if (!inside(r)) {
    // 翻转到挂件左侧：左移 396+56
    RECT l = r;
    l.right = anchor.left - 56;
    l.left = l.right - wPx;
    if (inside(l)) {
      r = l;
    } else {
      // 四边 clamp（宁可偏离锚点也不越界）
      if (r.right > work.right) {
        const int dx = r.right - work.right;
        r.left -= dx;
        r.right -= dx;
      }
      if (r.left < work.left) {
        const int dx = work.left - r.left;
        r.left += dx;
        r.right += dx;
      }
      if (r.bottom > work.bottom) {
        const int dy = r.bottom - work.bottom;
        r.top -= dy;
        r.bottom -= dy;
      }
      if (r.top < work.top) {
        const int dy = work.top - r.top;
        r.top += dy;
        r.bottom += dy;
      }
    }
  }
  return r;
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------
SettingsWindow::~SettingsWindow() { Destroy(); }

bool SettingsWindow::Create(HINSTANCE hInst, Deps deps) {
  if (hwnd_) return true;
  hInst_ = hInst;
  deps_ = std::move(deps);
  if (!impl_) impl_ = new Impl();
  // X-05：建立"上次成功落盘"的快照（此刻内存值 == 磁盘值）。
  if (deps_.store) {
    committed_ = deps_.store->cfg.settings;
    hasCommitted_ = true;
    const std::wstring& g = deps_.store->cfg.settings.grid;
    const bool isPreset = (g == L"3x3" || g == L"4x4" || g == L"5x4");
    customGridEditing_ = !isPreset;
    if (!isPreset) customGrid_ = GridFromText(g, GridSpec{4, 3});
  }

  HRESULT hr = impl_->d2d.Acquire();
  if (FAILED(hr)) {
    Log::Error(L"SettingsWindow: D2D1CreateFactory 失败 " + HrText(hr));
    return false;
  }
  hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                           reinterpret_cast<IUnknown**>(impl_->dw.GetAddressOf()));
  if (FAILED(hr)) {
    Log::Error(L"SettingsWindow: DWriteCreateFactory 失败 " + HrText(hr));
    return false;
  }

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hInst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"MacFolder.Settings";
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    Log::Error(L"SettingsWindow: RegisterClassExW 失败 " + LastErrorText());
    return false;
  }
  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, L"MacFolder.Settings", L"MacFolder 设置",
                          WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, hInst, this);
  if (!hwnd_) {
    Log::Error(L"SettingsWindow: CreateWindowExW 失败 " + LastErrorText());
    return false;
  }
  // D74（2026-10-25）：**不设置 WDA_EXCLUDEFROMCAPTURE**。设置窗口也必须出现在
  //   用户的截图/录屏/远程桌面里；本产品已停用读屏背板，没有“自反馈”需要排除。
  Log::Info(L"SettingsWindow: 已创建（B6b 设置面板；材质/主题归 B7a-2 / B7b）");
  return true;
}

void SettingsWindow::Destroy() {
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  if (impl_) {
    if (impl_->memDC && impl_->oldBmp) {
      SelectObject(impl_->memDC, impl_->oldBmp);
      impl_->oldBmp = nullptr;
    }
    if (impl_->bmp) DeleteObject(impl_->bmp);
    if (impl_->memDC) DeleteDC(impl_->memDC);
    delete impl_;
    impl_ = nullptr;
  }
  visible_ = false;
}

void SettingsWindow::Layout() {
  const float s = ScaleOf(dpi_);
  float y = kPadT;
  titleRect_ = RECT{(LONG)(kPadL * s), (LONG)(y * s), (LONG)((kW - kPadR) * s),
                    (LONG)((y + kTitleH) * s)};
  y += kTitleH;

  rowRects_.assign(kRowCount, RECT{});
  groupRects_.assign(GroupTitles().size(), RECT{});
  int row = 0;
  for (size_t g = 0; g < GroupTitles().size(); ++g) {
    groupRects_[g] = RECT{(LONG)(kPadL * s), (LONG)(y * s), (LONG)((kW - kPadR) * s),
                          (LONG)((y + kGroupH) * s)};
    y += kGroupH;
    while (row < kRowCount && RowGroups()[(size_t)row] == (int)g) {
      rowRects_[(size_t)row] = RECT{(LONG)(kPadL * s), (LONG)(y * s), (LONG)((kW - kPadR) * s),
                                    (LONG)((y + kRowH) * s)};
      y += kRowH;
      ++row;
    }
    if (g + 1 < GroupTitles().size()) y += kGroupGap;
  }
  widthPx_ = (int)(kW * s);
  heightPx_ = (int)((y + kPadB) * s);
}

void SettingsWindow::ShowAt(const RECT& anchor, const RECT& work, UINT dpi) {
  if (!hwnd_) return;
  dpi_ = dpi ? dpi : 96;
  impl_->ReleaseText();   // DPI 变了，字号要按新 dpi 重建
  EndSliderDrag();        // 2026-11-01：上次隐藏时若有残留的拖动/捕获，这里兜底清掉
  EndWindowDrag();
  // X-05：面板每次打开都重新对齐快照（面板关闭期间磁盘/内存可能被别处改动）。
  if (deps_.store) {
    committed_ = deps_.store->cfg.settings;
    hasCommitted_ = true;
    const std::wstring& g = deps_.store->cfg.settings.grid;
    const bool isPreset = (g == L"3x3" || g == L"4x4" || g == L"5x4");
    if (!isPreset) {
      customGridEditing_ = true;
      customGrid_ = GridFromText(g, GridSpec{4, 3});
    } else if (!customGridEditing_) {
      customGridEditing_ = false;
    }
  }
  Layout();
  const RECT r = ComputeWindowRect(anchor, widthPx_, heightPx_, work);
  SetWindowPos(hwnd_, HWND_TOP, r.left, r.top, widthPx_, heightPx_,
               SWP_NOACTIVATE | SWP_SHOWWINDOW);
  dismissOnDeactivate_ = false;
  shownAt_ = GetTickCount64();
  visible_ = true;
  recording_ = false;
  paintRetryRemaining_ = kMaxPaintRetries;
  CancelPaintRetry();
  Paint();
  SetForegroundWindow(hwnd_);
  if (GetForegroundWindow() == hwnd_) {
    SetFocus(hwnd_);
    dismissOnDeactivate_ = true;
  }
  Log::Info(L"SettingsWindow: 显示 rect=(" + std::to_wstring(r.left) + L"," +
            std::to_wstring(r.top) + L") " + std::to_wstring(widthPx_) + L"x" +
            std::to_wstring(heightPx_) + L" @dpi" + std::to_wstring(dpi_));
}

void SettingsWindow::Hide() {
  if (!hwnd_) return;
  if (recording_) {
    recording_ = false;
  }
  // ---- 2026-11-01 修复：隐藏时必须结束滑块的拖动状态 ----
  //   修前只清 `recording_`：拖滑块时按 Esc / Alt+Tab / 点到别的窗口 ⇒ 系统自动释放捕获，
  //   `WM_LBUTTONUP` 不再送回本窗口 ⇒ `EndSliderDrag()` 永不执行 ⇒ `draggingRow_` 永久 ≥0。
  //   下次打开面板时 `WM_MOUSEMOVE` 只看 `draggingRow_ >= 0`，鼠标一划过那行就改写设置并落盘。
  EndSliderDrag();
  EndWindowDrag();
  CancelPaintRetry();
  ShowWindow(hwnd_, SW_HIDE);
  visible_ = false;
  Log::Info(L"SettingsWindow: 隐藏");
}

// ---------------------------------------------------------------------------
// 值读写（滑块换算只在这里 —— 设计-v6 §7.1.1 纪律 1）
// ---------------------------------------------------------------------------
namespace {
// 2026-11-01（KI-284）：行 → 配置字段名（**提交用**）。与 SetValue 的 switch 一一对应；
//   这里只给名字，不做任何值换算（换算仍然只在 SetValue 里，纪律 1）。
SettingField FieldForRow(int row) {
  switch (row) {
    case SettingsWindow::kRowTheme: return SettingField::Theme;
    case SettingsWindow::kRowGlass: return SettingField::GlassStrength;
    case SettingsWindow::kRowBlur: return SettingField::BackdropBlur;
    case SettingsWindow::kRowOpacity: return SettingField::GlassOpacity;
    case SettingsWindow::kRowVeil: return SettingField::VeilStrength;
    case SettingsWindow::kRowGrid: return SettingField::Grid;
    case SettingsWindow::kRowCustomGrid: return SettingField::Grid;
    case SettingsWindow::kRowWindowMode: return SettingField::WindowMode;
    case SettingsWindow::kRowCollapse: return SettingField::CollapseAfterLaunch;
    case SettingsWindow::kRowAutostart: return SettingField::Autostart;
    case SettingsWindow::kRowCoexist: return SettingField::CoexistWarn;
    case SettingsWindow::kRowPortable: return SettingField::Portable;
    default: return SettingField::None;
  }
}

int SegmentCountForRow(int row) {
  if (row == SettingsWindow::kRowWindowMode) return 2;
  if (row == SettingsWindow::kRowGrid) return 4;
  return 3;
}

const wchar_t* SegmentLabelForRow(int row, int idx) {
  if (row == SettingsWindow::kRowTheme) {
    static const wchar_t* kThemeLabels[] = {L"深色", L"浅色", L"跟随系统"};
    return kThemeLabels[std::clamp(idx, 0, 2)];
  }
  if (row == SettingsWindow::kRowWindowMode) {
    static const wchar_t* kModeLabels[] = {L"缩放", L"固定"};
    return kModeLabels[std::clamp(idx, 0, 1)];
  }
  static const wchar_t* kGridLabels[] = {L"3×3", L"4×4", L"5×4", L"自定义"};
  return kGridLabels[std::clamp(idx, 0, 3)];
}
}  // namespace

int SettingsWindow::ValueOf(int row) const {
  if (!deps_.store || row < 0 || row >= kRowCount) return 0;
  const Settings& s = deps_.store->cfg.settings;
  switch (row) {
    case kRowTheme: {
      if (s.theme == L"dark") return 0;
      if (s.theme == L"light") return 1;
      return 2;
    }
    case kRowGlass:
      return (int)lround(std::clamp(s.glassStrength, 0.0, 1.0) * 100.0);
    case kRowBlur:
      return (int)lround(std::clamp(s.backdropBlur, 0.0, 1.0) * 100.0);
    case kRowOpacity:
      return (int)lround(std::clamp(s.glassOpacity, 0.0, 1.0) * 100.0);
    case kRowVeil:
      return (int)lround(std::clamp(s.veilStrength, 0.0, 1.0) * 100.0);
    case kRowGrid: {
      if (customGridEditing_) return 3;
      if (s.grid == L"3x3") return 0;
      if (s.grid == L"4x4") return 1;
      if (s.grid == L"5x4") return 2;
      return 3;   // 自定义
    }
    case kRowCustomGrid: {
      const GridSpec g = GridFromText(s.grid);
      return g.cols * 10 + g.rows;
    }
    case kRowWindowMode:
      return (NormalizeWindowMode(s.windowMode, false) == L"fixed") ? 1 : 0;
    case kRowCollapse: return s.collapseAfterLaunch ? 1 : 0;
    case kRowAutostart: return s.autostart ? 1 : 0;
    case kRowCoexist: return s.coexistWarn ? 1 : 0;
    case kRowPortable: return s.portable ? 1 : 0;
    default: return 0;   // 热键 / 数据目录：不是"整数值"
  }
}

bool SettingsWindow::SetValue(int row, int value, bool commit, bool force) {
  if (!deps_.store || row < 0 || row >= kRowCount) return false;
  // N-07：仅正在拖动的滑块只预览。换字段时先提交滑块，避免两个字段共用一次回调。
  //   KI-284 修了 `BeginSliderDrag`/`EndSliderDrag`，但真正高频的 `WM_MOUSEMOVE` 走的是
  //   `ActivateRow(row, x)`（默认 `commit = true`）⇒ 拖动时每个整数变化都 onChanged →
  //   `ApplySettingsChange` → `Persist()`（临时文件 + ReplaceFileW + FlushFileBuffers），
  //   还会对每个 widget 重订阅抓帧/重建位移场。一次拖动最多 100 次同步落盘。
  //   ⇒ 把不变量收到唯一实现里，调用方不必"自觉"。
  //   `EndSliderDrag` 先把 `draggingRow_` 置 -1 再调本函数，语义不受影响。
  if (draggingRow_ == row) {
    commit = false;
  } else if (draggingRow_ >= 0) {
    EndSliderDrag();
  }
  Settings& s = deps_.store->cfg.settings;
  const bool prevCustomEditing = customGridEditing_;
  bool changed = false;

  switch (row) {
    case kRowTheme: {
      static const wchar_t* kThemes[] = {L"dark", L"light", L"auto"};
      const int i = std::clamp(value, 0, 2);
      if (s.theme != kThemes[i]) {
        s.theme = kThemes[i];
        changed = true;
      }
      break;
    }
    case kRowGlass: {
      const int v = std::clamp(value, 0, 100);
      const double nv = (double)v / 100.0;   // ← 0–100 → 0–1，换算**只在这里**
      if (std::fabs(s.glassStrength - nv) > 1e-9) {
        s.glassStrength = nv;
        changed = true;
      }
      break;
    }
    case kRowBlur: {
      const int v = std::clamp(value, 0, 100);
      const double nv = (double)v / 100.0;   // ← 0–100 → 0–1，换算**只在这里**
      if (std::fabs(s.backdropBlur - nv) > 1e-9) {
        s.backdropBlur = nv;
        changed = true;
      }
      break;
    }
    case kRowOpacity: {
      const int v = std::clamp(value, 0, 100);
      const double nv = (double)v / 100.0;
      if (std::fabs(s.glassOpacity - nv) > 1e-9) {
        s.glassOpacity = nv;
        changed = true;
      }
      break;
    }
    case kRowVeil: {
      const int v = std::clamp(value, 0, 100);
      const double nv = (double)v / 100.0;
      if (std::fabs(s.veilStrength - nv) > 1e-9) {
        s.veilStrength = nv;
        changed = true;
      }
      break;
    }
    case kRowGrid: {
      static const wchar_t* kGrids[] = {L"3x3", L"4x4", L"5x4"};
      const int i = std::clamp(value, 0, 3);
      if (i < 3) {
        const bool wasCustom = customGridEditing_;
        customGridEditing_ = false;
        if (s.grid != kGrids[i]) {
          s.grid = kGrids[i];
          changed = true;
        } else if (wasCustom) {
          Paint();
        }
      } else {
        const bool wasCustom = customGridEditing_;
        customGridEditing_ = true;
        if (!IsValidGrid(customGrid_)) customGrid_ = GridSpec{4, 3};
        const std::wstring customText = FormatGridText(customGrid_);
        if (s.grid != customText) {
          s.grid = customText;
          changed = true;
        } else if (!wasCustom) {
          Paint();
        }
      }
      break;
    }
    case kRowWindowMode: {
      static const wchar_t* kModes[] = {L"zoom", L"fixed"};
      const int i = std::clamp(value, 0, 1);
      if (s.windowMode != kModes[i]) {
        s.windowMode = kModes[i];
        changed = true;
      }
      break;
    }
    case kRowCollapse:
      if (s.collapseAfterLaunch != (value != 0)) {
        s.collapseAfterLaunch = (value != 0);
        changed = true;
      }
      break;
    case kRowAutostart:
      if (s.autostart != (value != 0)) {
        s.autostart = (value != 0);
        changed = true;
      }
      break;
    case kRowCoexist:
      if (s.coexistWarn != (value != 0)) {
        s.coexistWarn = (value != 0);
        changed = true;
      }
      break;
    case kRowPortable:
      if (s.portable != (value != 0)) {
        s.portable = (value != 0);
        changed = true;
      }
      break;
    default:
      return false;   // 热键 / 数据目录由专门入口处理
  }

  if (changed || force) {
    if (changed) ++changedCount_;
    if (commit) {
      // KI-284：松手强制提交时即使没有 changed，也能从行号取到字段。
      const auto fn = FieldForRow(row);
      if (fn != SettingField::None) {
        const std::wstring field = SettingFieldName(fn);
        if (changed) Log::Info(L"SettingsWindow: " + field + L" 改变 → 通知落盘");
        else Log::Info(L"SettingsWindow: " + field + L" 拖动结束 → 提交一次落盘");
        // X-05：落盘失败 ⇒ 回滚内存值并重绘（不再让失败值继续存活）。
        if (!CommitOrRollback(fn)) {
          customGridEditing_ = prevCustomEditing;
          Paint();
          return false;
        }
      }
    } else if (changed && deps_.onPreview) {
      const auto fn = FieldForRow(row);
      if (fn != SettingField::None) deps_.onPreview(fn);
    }
    Paint();
  }
  return changed;
}

// X-05（2026-12-22）：提交落盘；失败则把内存 settings 回滚到上次成功落盘的快照。
//   修前 `onChanged` 返回 void：落盘失败时内存里已改成新值且不回滚，面板继续显示新值，
//   而热键/自启等外部副作用被跳过 ⇒ "面板显示"与"实际状态"不一致；更糟的是之后任意一次
//   落盘成功（移动挂件、改条目、退出保存）都会把这个失败值一并写进磁盘，与提示里的
//   "重启后恢复原值"正好相反。
bool SettingsWindow::StepCustomGrid(int dCols, int dRows, bool commit) {
  if (!deps_.store) return false;
  if (draggingRow_ >= 0) EndSliderDrag();
  Settings& s = deps_.store->cfg.settings;
  const GridSpec cur = GridFromText(s.grid);
  const GridSpec next{
      std::clamp(cur.cols + dCols, kMinGridCols, kMaxGridCols),
      std::clamp(cur.rows + dRows, kMinGridRows, kMaxGridRows),
  };
  if (next.cols == cur.cols && next.rows == cur.rows) return false;

  const GridSpec prevCustom = customGrid_;
  const bool prevEditing = customGridEditing_;
  customGrid_ = next;
  customGridEditing_ = true;
  s.grid = FormatGridText(next);
  ++changedCount_;
  if (commit) {
    Log::Info(L"SettingsWindow: 自定义网格 → " + s.grid + L" → 通知落盘");
    if (!CommitOrRollback(SettingField::Grid)) {
      customGrid_ = prevCustom;
      customGridEditing_ = prevEditing;
      Paint();
      return false;
    }
  }
  Paint();
  return true;
}

bool SettingsWindow::CommitOrRollback(SettingField field) {
  if (!deps_.store) return false;
  if (!hasCommitted_) {
    // 兜底：正常路径由 Create/ShowAt 建立快照（那时内存值 == 磁盘值）。这里若真走到，
    //   快照取的是"已被本次改动污染"的值，回滚将是空操作 —— 记一条 Warn 便于发现。
    Log::Warn(L"SettingsWindow: committed 快照缺失（应已由 Create/ShowAt 建立）");
    committed_ = deps_.store->cfg.settings;
    hasCommitted_ = true;
  }
  bool saved = true;
  if (deps_.onChanged) saved = deps_.onChanged(field);
  if (saved) {
    committed_ = deps_.store->cfg.settings;   // 成功 ⇒ 快照前移
    return true;
  }
  // 失败 ⇒ 内存值回滚（面板读的就是这份 cfg.settings，回滚后重绘即与磁盘一致）
  const Settings failed = deps_.store->cfg.settings;
  deps_.store->cfg.settings = committed_;
  if (deps_.onPreview) deps_.onPreview(field);
  Log::Warn(L"SettingsWindow: " + std::wstring(SettingFieldName(field)) +
            L" 落盘失败 → 内存值已回滚到上次成功落盘的状态");
  // 逐字段记下被丢弃的值，便于排查（不打印整份 settings，避免噪声）
  if (failed.theme != committed_.theme) {
    Log::Warn(L"SettingsWindow:   丢弃 theme=" + failed.theme + L"（保持 " + committed_.theme + L"）");
  }
  if (failed.hotkey != committed_.hotkey) {
    Log::Warn(L"SettingsWindow:   丢弃 hotkey=" + failed.hotkey + L"（保持 " + committed_.hotkey + L"）");
  }
  if (failed.autostart != committed_.autostart) {
    Log::Warn(std::wstring(L"SettingsWindow:   丢弃 autostart=") + (failed.autostart ? L"on" : L"off") +
              L"（保持 " + (committed_.autostart ? L"on" : L"off") + L"）");
  }
  return false;
}

bool SettingsWindow::SetHotkeyText(const std::wstring& text) {
  if (!deps_.store) return false;
  const HotkeySpec spec = ParseHotkey(text);
  if (!spec.ok) {
    Log::Warn(L"SettingsWindow: 热键 \"" + text + L"\" 不合法（需至少一个修饰键 + 主键）");
    return false;
  }
  const std::wstring canon = FormatHotkey(spec);
  if (deps_.store->cfg.settings.hotkey == canon) return false;
  EndSliderDrag();  // 热键不经过 SetValue，也要先结束预览
  deps_.store->cfg.settings.hotkey = canon;
  ++changedCount_;
  Log::Info(L"SettingsWindow: hotkey 改变 → " + canon + L"（通知落盘 + 重新注册）");
  // X-05：落盘失败 ⇒ 回滚内存值（热键从未注册，面板也不得显示新值）。
  if (!CommitOrRollback(SettingField::Hotkey)) {
    Paint();
    return false;
  }
  Paint();
  return true;
}

// ---------------------------------------------------------------------------
// 命中与交互
// ---------------------------------------------------------------------------
bool SettingsWindow::HitRow(POINT pt, int* row) const {
  // 2026-11-30：`rowRects_` 由 `Layout()` `assign(kRowCount)`；未布局时为空 ⇒ 必须夹住，
  //   否则 `WM_LBUTTONDOWN` 一进来就下标越界（空 vector 的 operator[] 是 UB，不是断言）。
  const int n = (std::min)((int)kRowCount, (int)rowRects_.size());
  for (int i = 0; i < n; ++i) {
    if (PtInRect(&rowRects_[(size_t)i], pt)) {
      if (row) *row = i;
      return true;
    }
  }
  return false;
}

RECT SettingsWindow::rowRectForTest(int row) const {
  if (row < 0 || row >= (int)rowRects_.size()) return RECT{};
  return rowRects_[(size_t)row];
}

void SettingsWindow::ActivateRow(int row, int subX, bool commit) {
  if (!deps_.store) return;
  if (row < 0 || row >= (int)rowRects_.size()) return;   // 未布局/越界防御（同上）
  const RECT rr = rowRects_[(size_t)row];
  const int right = rr.right;
  const float s = ScaleOf(dpi_);

  switch (RowKinds()[(size_t)row]) {
    case Kind::Segment: {
      const int segLeft = right - (int)(kSegW * s);
      // ---- 2026-11-01 修复：只有点在**分段控件内**才改值 ----
      //   修前无下界：点在这一行左侧的标签/提示文字上，`(subX-segLeft)/optionW`
      //   得负数，clamp 成 0 ⇒ 主题被静默改成「深色」并落盘（绘制区与命中区不一致）。
      if (subX < segLeft) break;
      const int count = SegmentCountForRow(row);
      const float optW = (kSegW / (float)count) * s;
      const int idx = std::clamp((int)((subX - segLeft) / optW), 0, count - 1);
      SetSegmentIndex(row, idx, commit);
      break;
    }
    case Kind::Toggle: {
      // ---- 2026-12-10（B-2）：只有点在**开关控件内**才翻转 ----
      //   修前无下界：点这一行左侧的标签/提示文字也会翻转并**立即落盘**（绘制区只有
      //   40×23 DIP，命中区却是整行 38 DIP × 全宽）。Segment / Slider 已于 2026-11-01 补过
      //   同一条下界，Toggle 是漏修的第三类 —— 三者现在同一口径。
      const int toggleLeft = right - (int)(kToggleW * s);
      if (subX < toggleLeft) break;
      SetValue(row, ValueOf(row) ? 0 : 1, commit);
      break;
    }
    case Kind::Slider: {
      const int trackLeft = right - (int)(kSliderW * s);
      // ---- 同上：点标签区不得改值（修前会把滑块写成 0 并立即落盘）----
      if (subX < trackLeft) break;
      const int v = (int)lround((double)(subX - trackLeft) / (kSliderW * s) * 100.0);
      SetValue(row, v, commit);
      break;
    }
    case Kind::Hotkey: {
      // 行尾按钮 = 录制；按行本身不做事
      const int btnLeft = right - (int)(kBtnW * s);
      if (subX >= btnLeft) {
        recording_ = !recording_;
        Log::Info(recording_ ? L"SettingsWindow: 开始录制热键（按一次组合键，Esc 取消）"
                             : L"SettingsWindow: 取消录制热键");
        Paint();
      }
      break;
    }
    case Kind::ReadOnly: {
      const int btnLeft = right - (int)(kBtnW * s);
      if (subX >= btnLeft && deps_.onOpenDataDir) deps_.onOpenDataDir();
      break;
    }
    case Kind::Stepper: {
      const int ctrlLeft = right - (int)(kSegW * s);
      if (subX < ctrlLeft) break;
      const float capW = kStepperCapW * s;
      const float btnW = kStepperBtnW * s;
      const float gap = kStepperGap * s;
      const float rel = (float)(subX - ctrlLeft);
      if (rel < btnW) {
        StepCustomGrid(-1, 0, commit);
      } else if (rel >= capW - btnW && rel < capW) {
        StepCustomGrid(+1, 0, commit);
      } else if (rel >= capW + gap && rel < capW + gap + btnW) {
        StepCustomGrid(0, -1, commit);
      } else if (rel >= capW + gap + capW - btnW && rel <= kSegW * s) {
        StepCustomGrid(0, +1, commit);
      }
      break;
    }
    case Kind::Button:
      break;
  }
}

bool SettingsWindow::SetSegmentIndex(int row, int idx, bool commit) {
  return SetValue(row, idx, commit);
}

bool SettingsWindow::ClickAt(POINT ptClient) {
  int row = -1;
  if (!HitRow(ptClient, &row)) return false;
  focusRow_ = row;
  ActivateRow(row, ptClient.x);
  return true;
}

bool SettingsWindow::CommitRecordedHotkey(const std::wstring& text) {
  recording_ = false;
  // B14-06：即便录制到与当前相同的热键（SetHotkeyText 提前返回 false、不重复落盘），
  // 也必须立即重绘以退出“按键… / 取消”录制态界面。
  if (!SetHotkeyText(text)) {
    Paint();
    return false;
  }
  return true;
}

bool SettingsWindow::IsInteractiveControlPoint(int row, int xClient) const {
  if (row < 0 || row >= (int)rowRects_.size()) return false;
  const int right = rowRects_[(size_t)row].right;
  const float s = ScaleOf(dpi_);
  switch (RowKinds()[(size_t)row]) {
    case Kind::Segment:
    case Kind::Stepper: return xClient >= right - (int)(kSegW * s);
    case Kind::Toggle: return xClient >= right - (int)(kToggleW * s);
    case Kind::Slider: return xClient >= right - (int)(kSliderW * s);
    case Kind::Hotkey:
    case Kind::ReadOnly: return xClient >= right - (int)(kBtnW * s);
    case Kind::Button: return false;
  }
  return false;
}

void SettingsWindow::BeginWindowDrag(POINT ptScreen) {
  if (!hwnd_) return;
  EndSliderDrag();
  RECT wr{};
  if (!GetWindowRect(hwnd_, &wr)) return;
  winDragging_ = true;
  winDragMoved_ = false;
  winDragStartScreen_ = ptScreen;
  winDragStartPos_ = POINT{wr.left, wr.top};
  SetCapture(hwnd_);
}

void SettingsWindow::UpdateWindowDrag(POINT ptScreen) {
  if (!winDragging_ || !hwnd_) return;
  const int dx = ptScreen.x - winDragStartScreen_.x;
  const int dy = ptScreen.y - winDragStartScreen_.y;
  if (!winDragMoved_) {
    if (std::abs(dx) <= 3 && std::abs(dy) <= 3) return;
    winDragMoved_ = true;
  }
  int nx = winDragStartPos_.x + dx;
  int ny = winDragStartPos_.y + dy;
  HMONITOR mon = MonitorFromPoint(ptScreen, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (mon && GetMonitorInfoW(mon, &mi)) {
    const RECT& work = mi.rcWork;
    const int minVisibleX = (std::min)(widthPx_, (int)(80.0f * ScaleOf(dpi_)));
    const int minVisibleY = (std::min)(heightPx_, (int)(48.0f * ScaleOf(dpi_)));
    const int minX = (int)work.left - widthPx_ + minVisibleX;
    const int maxX = (int)work.right - minVisibleX;
    const int minY = (int)work.top;
    const int maxY = (work.bottom - minVisibleY > work.top) ? (int)(work.bottom - minVisibleY) : (int)work.top;
    nx = std::clamp(nx, minX, (std::max)(minX, maxX));
    ny = std::clamp(ny, minY, (std::max)(minY, maxY));
  }
  SetWindowPos(hwnd_, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void SettingsWindow::EndWindowDrag() {
  if (!winDragging_) return;
  winDragging_ = false;
  winDragMoved_ = false;
  if (hwnd_ && GetCapture() == hwnd_) ReleaseCapture();
}

bool SettingsWindow::IsSliderTrackX(int row, int xClient) const {
  if (row < 0 || row >= (int)rowRects_.size()) return false;
  if (RowKinds()[(size_t)row] != Kind::Slider) return false;
  const int trackLeft = rowRects_[(size_t)row].right - (int)(kSliderW * ScaleOf(dpi_));
  return xClient >= trackLeft;
}

void SettingsWindow::BeginSliderDrag(int row, int xClient) {
  if (draggingRow_ != row) EndSliderDrag();
  // B14-05：点在滑块左侧标签/空白区不得进入拖动，否则松手 EndSliderDrag 会把原小数四舍五入落盘。
  if (!IsSliderTrackX(row, xClient)) return;
  draggingRow_ = row;
  SetCapture(hwnd_);
  // 拖动第一帧只预览（commit=false）：落盘统一在 EndSliderDrag 提交一次
  ActivateRow(row, xClient, /*commit=*/false);
}

void SettingsWindow::EndSliderDrag() {
  if (draggingRow_ < 0) return;
  const int row = draggingRow_;
  draggingRow_ = -1;
  if (GetCapture() == hwnd_) ReleaseCapture();
  // 2026-11-01（KI-284）：拖动期间只预览，松手这里**提交一次**。
  //   修前 `WM_MOUSEMOVE` 每个整数变化都 onChanged → Persist → SaveAtomic
  //   （写临时文件 + ReplaceFile + FlushFileBuffers），一次拖动最多 100 次落盘、
  //   100 次全量重绘，全部在鼠标消息里同步做。
  SetValue(row, ValueOf(row), /*commit=*/true, /*force=*/true);
}

bool SettingsWindow::HandleKeyDown(UINT vk) {
  if (!visible_) return false;
  if (recording_) {
    if (vk == VK_ESCAPE) {
      recording_ = false;
      Paint();
      return true;
    }
    // 修饰键本身不算主键
    if (vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT || vk == VK_LWIN || vk == VK_RWIN)
      return true;
    UINT mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
    if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) mods |= MOD_WIN;
    HotkeySpec spec;
    spec.vk = vk;
    spec.mods = mods | MOD_NOREPEAT;
    spec.ok = (mods != 0);
    if (!spec.ok) {
      Log::Warn(L"SettingsWindow: 录制到裸键（无修饰键），已忽略");
      return true;
    }
    const std::wstring text = FormatHotkey(spec);
    CommitRecordedHotkey(text);
    return true;
  }

  switch (vk) {
    case VK_ESCAPE:
      Hide();
      return true;
    case VK_TAB:
      EndSliderDrag();
      focusRow_ = (focusRow_ + (GetKeyState(VK_SHIFT) & 0x8000 ? kRowCount - 1 : 1)) % kRowCount;
      Paint();
      return true;
    case VK_SPACE:
    case VK_RETURN: {
      const Kind k = RowKinds()[(size_t)focusRow_];
      if (k == Kind::Toggle) {
        SetValue(focusRow_, ValueOf(focusRow_) ? 0 : 1);
      } else if (k == Kind::Segment) {
        const int count = SegmentCountForRow(focusRow_);
        SetValue(focusRow_, (ValueOf(focusRow_) + 1) % count);
      } else if (k == Kind::Stepper) {
        const GridSpec cur = deps_.store ? GridFromText(deps_.store->cfg.settings.grid) : GridSpec{3, 3};
        const int nextCols = (cur.cols >= kMaxGridCols) ? kMinGridCols : (cur.cols + 1);
        StepCustomGrid(nextCols - cur.cols, 0);
      } else if (k == Kind::Hotkey) {
        recording_ = true;
        Paint();
      }
      return true;
    }
    case VK_LEFT:
      if (RowKinds()[(size_t)focusRow_] == Kind::Stepper) {
        StepCustomGrid(-1, 0);
        return true;
      }
      break;
    case VK_RIGHT:
      if (RowKinds()[(size_t)focusRow_] == Kind::Stepper) {
        StepCustomGrid(+1, 0);
        return true;
      }
      break;
    case VK_UP:
      if (RowKinds()[(size_t)focusRow_] == Kind::Stepper) {
        StepCustomGrid(0, +1);
        return true;
      }
      break;
    case VK_DOWN:
      if (RowKinds()[(size_t)focusRow_] == Kind::Stepper) {
        StepCustomGrid(0, -1);
        return true;
      }
      break;
    default:
      break;
  }
  return false;
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------
void SettingsWindow::Paint() {
  if (!impl_ || !impl_->d2d || !impl_->dw) return;
  if (widthPx_ <= 0 || heightPx_ <= 0) return;

  // ---- 位图（尺寸变才重建）----
  if (impl_->bmpW != widthPx_ || impl_->bmpH != heightPx_) {
    // 2026-10-25（P2）：位图仍被 SelectObject 选进 memDC 时 DeleteObject 会失败，
    //   DPI/尺寸变化一次就漏一张面板大小的 DIB。删除前先把旧对象选回去。
    if (impl_->memDC && impl_->oldBmp) {
      SelectObject(impl_->memDC, impl_->oldBmp);
      impl_->oldBmp = nullptr;
    }
    if (impl_->bmp) DeleteObject(impl_->bmp);
    impl_->bmp = nullptr;
    if (impl_->memDC) DeleteDC(impl_->memDC);
    impl_->memDC = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = widthPx_;
    bi.bmiHeader.biHeight = -heightPx_;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    impl_->bmp = CreateDIBSection(impl_->memDC, &bi, DIB_RGB_COLORS, &impl_->bits, nullptr, 0);
    if (!impl_->bmp) {
      Log::Error(L"SettingsWindow: CreateDIBSection 失败");
      return;
    }
    impl_->oldBmp = SelectObject(impl_->memDC, impl_->bmp);
    impl_->bmpW = widthPx_;
    impl_->bmpH = heightPx_;
  }

  if (!impl_->rt) {
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        0, 0, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(impl_->d2d->CreateDCRenderTarget(&props, impl_->rt.GetAddressOf())) || !impl_->rt) {
      Log::Error(L"SettingsWindow: CreateDCRenderTarget 失败");
      impl_->brush.Reset();
      impl_->rt.Reset();
      SchedulePaintRetry();
      return;
    }
    impl_->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    HRESULT hrBrush = E_FAIL;
#ifdef MF_WITH_PROBES
    if (injectBrushFailOnce_) {
      injectBrushFailOnce_ = false;
      hrBrush = E_OUTOFMEMORY;
    } else
#endif
    {
      hrBrush = impl_->rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1),
                                                 impl_->brush.GetAddressOf());
    }
    if (FAILED(hrBrush) || !impl_->brush) {
      Log::Error(L"SettingsWindow: CreateSolidColorBrush 失败 " + HrText(hrBrush));
      impl_->brush.Reset();
      impl_->rt.Reset();
      SchedulePaintRetry();
      return;
    }
  }
  if (!impl_->brush) {
    impl_->rt.Reset();
    SchedulePaintRetry();
    return;
  }

  RECT rc{0, 0, widthPx_, heightPx_};
  if (FAILED(impl_->rt->BindDC(impl_->memDC, &rc))) {
    Log::Error(L"SettingsWindow: BindDC 失败");
    impl_->brush.Reset();
    impl_->rt.Reset();
    SchedulePaintRetry();
    return;
  }
  impl_->rt->BeginDraw();
  impl_->rt->Clear(D2D1::ColorF(0, 0.0f));

  const float s = ScaleOf(dpi_);
  const D2D1_RECT_F sheetRect = D2D1::RectF(0.5f, 0.5f, widthPx_ - 0.5f, heightPx_ - 0.5f);
  const D2D1_ROUNDED_RECT sheet = D2D1::RoundedRect(sheetRect, kRadius * s, kRadius * s);
  const auto& mode = deps_.store ? deps_.store->cfg.settings.theme : std::wstring(L"dark");
  const bool light = mode == L"light" || (mode == L"auto" && !SystemPrefersDarkApps());
  const auto ink = [light](float alpha) {
    return light ? D2D1::ColorF(0.06f, 0.07f, 0.10f, alpha) : D2D1::ColorF(1.f, 1.f, 1.f, alpha);
  };
  const auto kSheet =
      light ? D2D1::ColorF(.95f, .965f, .99f, .87f) : D2D1::ColorF(.12f, .13f, .165f, .85f);
  const auto kBorder = ink(.16f), kTitle = ink(.95f), kGroup = ink(.66f), kLabel = ink(.90f);
  const auto kHint = ink(.64f), kSegTrack = ink(.09f);
  const auto kSegSel = light ? D2D1::ColorF(1.f, 1.f, 1.f, .94f) : D2D1::ColorF(1.f, 1.f, 1.f, .92f);
  const auto kSegSelText = light ? D2D1::ColorF(.05f, .06f, .09f, .96f) : D2D1::ColorF(.07f, .07f, .08f, 1.f);
  const auto kTrack = ink(.16f), kBtn = ink(.11f), kDivider = ink(.07f);
  const auto kAccent = light ? D2D1::ColorF(.00f, .44f, .92f, 1.f) : D2D1::ColorF(.04f, .52f, 1.f, 1.f);
  const auto kKnob = D2D1::ColorF(1.f, 1.f, 1.f, .98f);

  auto makeLinearBrush = [&](const D2D1_GRADIENT_STOP* stops, UINT32 count,
                             D2D1_POINT_2F p0, D2D1_POINT_2F p1) -> ComPtr<ID2D1LinearGradientBrush> {
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(impl_->rt->CreateGradientStopCollection(stops, count, coll.GetAddressOf())) || !coll) {
      return nullptr;
    }
    ComPtr<ID2D1LinearGradientBrush> gb;
    if (FAILED(impl_->rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(p0, p1),
                                                    coll.Get(), gb.GetAddressOf()))) {
      return nullptr;
    }
    return gb;
  };

  // 2026-12-29：苹果原生半透明磨砂玻璃面板（舒展 26 DIP 圆角 + 垂直柔和雾面渐变 + 顶部镜面光晕 + 方向亮边）
  const D2D1_GRADIENT_STOP sheetStops[2] = {
      {0.0f, light ? D2D1::ColorF(.975f, .985f, 1.00f, .89f)
                   : D2D1::ColorF(.155f, .170f, .210f, .87f)},
      {1.0f, light ? D2D1::ColorF(.915f, .940f, .980f, .85f)
                   : D2D1::ColorF(.095f, .105f, .135f, .83f)},
  };
  ComPtr<ID2D1LinearGradientBrush> sheetGrad = makeLinearBrush(
      sheetStops, 2, D2D1::Point2F(0.0f, sheetRect.top), D2D1::Point2F(0.0f, sheetRect.bottom));
  if (sheetGrad) {
    impl_->rt->FillRoundedRectangle(sheet, sheetGrad.Get());
  } else {
    impl_->brush->SetColor(kSheet);
    impl_->rt->FillRoundedRectangle(sheet, impl_->brush.Get());
  }

  // 顶部柔和镜面光泽带（前 26% 高度平滑衰减）
  const D2D1_GRADIENT_STOP sheenStops[2] = {
      {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, light ? 0.22f : 0.085f)},
      {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
  };
  const float sheenH = (sheetRect.bottom - sheetRect.top) * 0.26f;
  ComPtr<ID2D1LinearGradientBrush> sheenGrad = makeLinearBrush(
      sheenStops, 2, D2D1::Point2F(0.0f, sheetRect.top),
      D2D1::Point2F(0.0f, sheetRect.top + sheenH));
  if (sheenGrad) {
    impl_->rt->FillRoundedRectangle(sheet, sheenGrad.Get());
  }

  // 方向性镜面亮边（左上迎光清亮，右下柔和收敛）+ 极细内高光环
  const D2D1_GRADIENT_STOP rimStops[2] = {
      {0.0f, light ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f)
                   : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f)},
      {1.0f, light ? D2D1::ColorF(0.06f, 0.08f, 0.12f, 0.16f)
                   : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f)},
  };
  ComPtr<ID2D1LinearGradientBrush> rimGrad = makeLinearBrush(
      rimStops, 2, D2D1::Point2F(sheetRect.left, sheetRect.top),
      D2D1::Point2F(sheetRect.right, sheetRect.bottom));
  if (rimGrad) {
    impl_->rt->DrawRoundedRectangle(sheet, rimGrad.Get(), 1.1f);
  } else {
    impl_->brush->SetColor(kBorder);
    impl_->rt->DrawRoundedRectangle(sheet, impl_->brush.Get(), 1.0f);
  }
  const D2D1_ROUNDED_RECT innerSheet = D2D1::RoundedRect(
      D2D1::RectF(1.75f, 1.75f, widthPx_ - 1.75f, heightPx_ - 1.75f),
      std::max(1.0f, kRadius * s - 1.25f), std::max(1.0f, kRadius * s - 1.25f));
  const D2D1_GRADIENT_STOP innerStops[2] = {
      {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, light ? 0.42f : 0.11f)},
      {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
  };
  ComPtr<ID2D1LinearGradientBrush> innerGrad = makeLinearBrush(
      innerStops, 2, D2D1::Point2F(innerSheet.rect.left, innerSheet.rect.top),
      D2D1::Point2F(innerSheet.rect.right, innerSheet.rect.bottom));
  if (innerGrad) {
    impl_->rt->DrawRoundedRectangle(innerSheet, innerGrad.Get(), 0.75f);
  }

  auto ensure = [&]() {
    return impl_->EnsureFormat(&impl_->fTitle, kTitleDip, dpi_) &&
           impl_->EnsureFormat(&impl_->fGroup, kGroupDip, dpi_) &&
           impl_->EnsureFormat(&impl_->fLabel, kLabelDip, dpi_) &&
           impl_->EnsureFormat(&impl_->fHint, kHintDip, dpi_) &&
           impl_->EnsureFormat(&impl_->fValue, kValueDip, dpi_) &&
           impl_->EnsureFormat(&impl_->fValueRight, kValueDip, dpi_,
                               DWRITE_TEXT_ALIGNMENT_TRAILING) &&
           impl_->EnsureFormat(&impl_->fSeg, 11.0f, dpi_, DWRITE_TEXT_ALIGNMENT_CENTER) &&
           impl_->EnsureFormat(&impl_->fSegSel, 11.0f, dpi_, DWRITE_TEXT_ALIGNMENT_CENTER);
  };
  if (!ensure()) {
    impl_->rt->EndDraw();
    return;
  }
  // P2-B：判据是"**当前** fValueRight 有没有 trimming"，不是"ellipsis 对象在不在"。
  //   旧写法只看后者 —— DPI 变化重建格式后 ellipsis 仍在，整块被跳过，省略号就没了。
  if (!impl_->ellipsis || impl_->trimmedFormat != impl_->fValueRight.Get()) {
    if (!impl_->ellipsis) {
      impl_->dw->CreateEllipsisTrimmingSign(impl_->fValueRight.Get(), impl_->ellipsis.GetAddressOf());
    }
    if (impl_->ellipsis) {
      DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      if (SUCCEEDED(impl_->fValueRight->SetTrimming(&tr, impl_->ellipsis.Get())))
        impl_->trimmedFormat = impl_->fValueRight.Get();
    }
  }

  auto text = [&](const std::wstring& t, const RECT& r, IDWriteTextFormat* fmt,
                  const D2D1_COLOR_F& color) {
    impl_->brush->SetColor(color);
    impl_->rt->DrawTextW(t.c_str(), (UINT32)t.size(), fmt, D2D1::RectF((float)r.left, (float)r.top,
                                                                       (float)r.right, (float)r.bottom),
                         impl_->brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
  };

  text(L"设置", titleRect_, impl_->fTitle.Get(), kTitle);
  for (size_t g = 0; g < GroupTitles().size(); ++g) {
    text(GroupTitles()[g], groupRects_[g], impl_->fGroup.Get(), kGroup);
    if (g + 1 < GroupTitles().size()) {
      const int y = groupRects_[g].bottom + (int)((kGroupGap * s) / 2) + 1;
      impl_->brush->SetColor(kDivider);
      impl_->rt->DrawLine(D2D1::Point2F((float)groupRects_[g].left, (float)y),
                          D2D1::Point2F((float)groupRects_[g].right, (float)y),
                          impl_->brush.Get(), 0.75f);
    }
  }

  const int right = (int)((kW - kPadR) * s);
  for (int i = 0; i < kRowCount; ++i) {
    const RECT rr = rowRects_[(size_t)i];
    if (i == focusRow_) {
      impl_->brush->SetColor(ink(.04f));
      impl_->rt->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF((float)rr.left - 4, (float)rr.top + 2,
                                        (float)rr.right + 4, (float)rr.bottom - 2),
                            8 * s, 8 * s),
          impl_->brush.Get());
    }
    // 行标 + 提示
    RECT labelR = rr;
    labelR.right = right - (int)(kSegW * s) - (int)(8 * s);
    labelR.top += (int)(5 * s);
    labelR.bottom = labelR.top + (int)(16 * s);
    text(RowLabels()[(size_t)i], labelR, impl_->fLabel.Get(),
         (RowKinds()[(size_t)i] == Kind::ReadOnly) ? kGroup : kLabel);
    const std::wstring hint = RowHints(i);
    if (!hint.empty()) {
      RECT hintR = rr;
      hintR.left = labelR.left;
      hintR.right = labelR.right;
      hintR.top = labelR.bottom;
      hintR.bottom = hintR.top + (int)(14 * s);
      text(hint, hintR, impl_->fHint.Get(), kHint);
    }

    const Kind kind = RowKinds()[(size_t)i];
    const int cy = (rr.top + rr.bottom) / 2;
    switch (kind) {
      case Kind::Segment: {
        const int left = right - (int)(kSegW * s);
        const int top = cy - (int)(kSegH * s / 2);
        impl_->brush->SetColor(kSegTrack);
        impl_->rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF((float)left, (float)top,
                                          (float)(left + (int)(kSegW * s)),
                                          (float)(top + (int)(kSegH * s))),
                              (kSegH * s) / 2, (kSegH * s) / 2),
            impl_->brush.Get());
        const int sel = ValueOf(i);
        const int count = SegmentCountForRow(i);
        const float optW = (kSegW / (float)count) * s;
        for (int k = 0; k < count; ++k) {
          const int ol = left + (int)(k * optW);
          const int oright = (k + 1 == count) ? (left + (int)(kSegW * s)) : (left + (int)((k + 1) * optW));
          const int ow = oright - ol;
          if (k == sel) {
            const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                D2D1::RectF((float)ol + 2, (float)top + 2, (float)(ol + ow) - 2,
                            (float)(top + (int)(kSegH * s)) - 2),
                10 * s, 10 * s);
            impl_->brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, light ? 0.10f : 0.22f));
            impl_->rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(pill.rect.left, pill.rect.top + 1.0f * s,
                                              pill.rect.right, pill.rect.bottom + 1.0f * s),
                                  pill.radiusX, pill.radiusY),
                impl_->brush.Get());
            impl_->brush->SetColor(kSegSel);
            impl_->rt->FillRoundedRectangle(pill, impl_->brush.Get());
            impl_->brush->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, light ? 0.65f : 0.28f));
            impl_->rt->DrawRoundedRectangle(pill, impl_->brush.Get(), 0.75f);
          }
          RECT tr{ol, top, ol + ow, top + (int)(kSegH * s)};
          const std::wstring label = SegmentLabelForRow(i, k);
          text(label, tr, (k == sel) ? impl_->fSegSel.Get() : impl_->fSeg.Get(),
               (k == sel) ? kSegSelText : kLabel);
        }
        break;
      }
      case Kind::Toggle: {
        const int left = right - (int)(kToggleW * s);
        const int top = cy - (int)(kToggleH * s / 2);
        const bool on = ValueOf(i) != 0;
        impl_->brush->SetColor(on ? kAccent : kTrack);
        impl_->rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF((float)left, (float)top,
                                          (float)(left + (int)(kToggleW * s)),
                                          (float)(top + (int)(kToggleH * s))),
                              (kToggleH * s) / 2, (kToggleH * s) / 2),
            impl_->brush.Get());
        const float kr = 9.5f * s;
        const float kx = on ? (float)(left + (int)(kToggleW * s)) - kr - 2 : (float)left + kr + 2;
        impl_->brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, light ? 0.16f : 0.28f));
        impl_->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, (float)cy + 1.0f * s), kr, kr),
                               impl_->brush.Get());
        impl_->brush->SetColor(kKnob);
        impl_->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, (float)cy), kr, kr),
                               impl_->brush.Get());
        break;
      }
      case Kind::Slider: {
        const int left = right - (int)(kSliderW * s);
        const int top = cy - (int)(kSliderH * s / 2);
        impl_->brush->SetColor(kTrack);
        impl_->rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF((float)left, (float)top,
                                          (float)(left + (int)(kSliderW * s)),
                                          (float)(top + (int)(kSliderH * s))),
                              (kSliderH * s) / 2, (kSliderH * s) / 2),
            impl_->brush.Get());
        const int v = ValueOf(i);
        const float fw = kSliderW * s * (v / 100.0f);
        impl_->brush->SetColor(kAccent);
        impl_->rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF((float)left, (float)top, (float)left + fw,
                                          (float)(top + (int)(kSliderH * s))),
                              (kSliderH * s) / 2, (kSliderH * s) / 2),
            impl_->brush.Get());
        const float kr = 8.0f * s;
        impl_->brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, light ? 0.18f : 0.30f));
        impl_->rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F((float)left + fw, (float)cy + 1.0f * s), kr, kr),
            impl_->brush.Get());
        impl_->brush->SetColor(kKnob);
        impl_->rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F((float)left + fw, (float)cy), kr, kr),
            impl_->brush.Get());
        impl_->brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, 0.08f));
        impl_->rt->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F((float)left + fw, (float)cy), kr, kr),
            impl_->brush.Get(), 0.75f);
        // 数值（0–100）
        RECT vr = rr;
        vr.right = left - (int)(8 * s);
        vr.left = vr.right - (int)(40 * s);
        text(std::to_wstring(v), vr, impl_->fValueRight.Get(), kLabel);
        break;
      }
      case Kind::Hotkey: {
        const int btnLeft = right - (int)(kBtnW * s);
        const int btnTop = cy - (int)(kBtnH * s / 2);
        RECT vr = rr;
        vr.right = btnLeft - (int)(8 * s);
        vr.left = vr.right - (int)(140 * s);
        text(recording_ ? L"按键…" : deps_.store ? deps_.store->cfg.settings.hotkey : L"",
             vr, impl_->fValueRight.Get(), recording_ ? kAccent : kLabel);
        impl_->brush->SetColor(kBtn);
        impl_->rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF((float)btnLeft, (float)btnTop,
                                          (float)(btnLeft + (int)(kBtnW * s)),
                                          (float)(btnTop + (int)(kBtnH * s))),
                              8 * s, 8 * s),
            impl_->brush.Get());
        text(recording_ ? L"取消" : L"录制",
             RECT{btnLeft, btnTop, btnLeft + (int)(kBtnW * s), btnTop + (int)(kBtnH * s)},
             impl_->fSeg.Get(), kLabel);
        break;
      }
      case Kind::ReadOnly: {
        const int btnLeft = right - (int)(kBtnW * s);
        const int btnTop = cy - (int)(kBtnH * s / 2);
        RECT vr = rr;
        vr.right = btnLeft - (int)(8 * s);
        vr.left = vr.right - (int)(200 * s);   // 路径较长：给足空间 + 省略号
        // 显示成 %APPDATA%\MacFolder 的紧凑形式：长路径右对齐会把开头裁掉，
        // 而这里**只读展示**的目的就是让用户认出"数据在哪"。
        std::wstring shown = ConfigStore::DefaultRoot();
        const std::wstring mid = L"\\AppData\\Roaming\\";
        const size_t at = shown.find(mid);
        if (at != std::wstring::npos) shown = L"%APPDATA%\\" + shown.substr(at + mid.size());
        text(shown, vr, impl_->fValueRight.Get(), kLabel);
        impl_->brush->SetColor(kBtn);
        impl_->rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF((float)btnLeft, (float)btnTop,
                                          (float)(btnLeft + (int)(kBtnW * s)),
                                          (float)(btnTop + (int)(kBtnH * s))),
                              8 * s, 8 * s),
            impl_->brush.Get());
        text(L"打开目录",
             RECT{btnLeft, btnTop, btnLeft + (int)(kBtnW * s), btnTop + (int)(kBtnH * s)},
             impl_->fSeg.Get(), kLabel);
        break;
      }
      case Kind::Stepper: {
        const int ctrlLeft = right - (int)(kSegW * s);
        const int top = cy - (int)(kSegH * s / 2);
        const int hPx = (int)(kSegH * s);
        const int capW = (int)(kStepperCapW * s);
        const int btnW = (int)(kStepperBtnW * s);
        const int cap2Left = ctrlLeft + (int)((kStepperCapW + kStepperGap) * s);
        const GridSpec g = deps_.store ? GridFromText(deps_.store->cfg.settings.grid) : GridSpec{3, 3};
        auto drawCap = [&](int x, int val, int minV, int maxV, const wchar_t* unit) {
          const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(
              D2D1::RectF((float)x, (float)top, (float)(x + capW), (float)(top + hPx)),
              (float)hPx * 0.5f, (float)hPx * 0.5f);
          impl_->brush->SetColor(kSegTrack);
          impl_->rt->FillRoundedRectangle(track, impl_->brush.Get());
          impl_->brush->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, light ? 0.55f : 0.16f));
          impl_->rt->DrawRoundedRectangle(track, impl_->brush.Get(), 0.75f);
          text(L"−", RECT{x, top, x + btnW, top + hPx}, impl_->fSegSel.Get(),
               (val <= minV) ? kHint : kLabel);
          text(std::to_wstring(val) + unit, RECT{x + btnW, top, x + capW - btnW, top + hPx},
               impl_->fSegSel.Get(), kLabel);
          text(L"+", RECT{x + capW - btnW, top, x + capW, top + hPx}, impl_->fSegSel.Get(),
               (val >= maxV) ? kHint : kLabel);
        };
        drawCap(ctrlLeft, g.cols, kMinGridCols, kMaxGridCols, L"列");
        drawCap(cap2Left, g.rows, kMinGridRows, kMaxGridRows, L"行");
        break;
      }
      case Kind::Button:
        break;
    }
  }

  const HRESULT endHr = impl_->rt->EndDraw();
  if (FAILED(endHr)) {
    // 2026-10-25（P3）：设备丢失/绘制失败不能静默 UpdateLayered 旧内容。
    // ⚠ 2026-11-30（P2-A）：只记日志就 return **不够**。D2D 的契约是 EndDraw 失败后
    //   RT 状态未定义，不丢弃重建的话之后每次 BeginDraw 都失败 ⇒ 面板永久停在最后
    //   一帧，而点击仍按旧布局生效（看不见的界面还在吃点击）。Renderer 在 11-01 已
    //   按同一方式修过（失败即 Reset、下一帧重建），这里补齐。
    Log::Warn(L"SettingsWindow: EndDraw 失败 " + HrText(endHr) + L"，丢弃渲染目标待下一帧重建");
    impl_->brush.Reset();
    impl_->rt.Reset();
    SchedulePaintRetry();
    return;
  }
  CancelPaintRetry();
  paintRetryRemaining_ = kMaxPaintRetries;
#ifdef MF_WITH_PROBES
  ++paintCount_;
#endif
  if (hwnd_) UpdateLayered();
}

void SettingsWindow::SchedulePaintRetry() {
  if (!hwnd_ || paintRetryScheduled_ || paintRetryRemaining_ <= 0) return;
  --paintRetryRemaining_;
  paintRetryScheduled_ = true;
  SetTimer(hwnd_, kPaintRetryTimerId, 100, nullptr);
}

void SettingsWindow::CancelPaintRetry() {
  if (paintRetryScheduled_ && hwnd_) {
    KillTimer(hwnd_, kPaintRetryTimerId);
  }
  paintRetryScheduled_ = false;
}

#ifdef MF_WITH_PROBES
void SettingsWindow::ResetRenderTargetForTest() {
  if (!impl_) return;
  impl_->brush.Reset();
  impl_->rt.Reset();
}

bool SettingsWindow::hasRenderTargetForTest() const {
  return impl_ && impl_->rt && impl_->brush;
}
#endif

void SettingsWindow::UpdateLayered() {
  if (!hwnd_ || !impl_ || !impl_->memDC) return;
  RECT wr{};
  GetWindowRect(hwnd_, &wr);
  POINT src{0, 0};
  POINT dst{wr.left, wr.top};
  SIZE sz{widthPx_, heightPx_};
  BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  if (!UpdateLayeredWindow(hwnd_, nullptr, &dst, &sz, impl_->memDC, &src, 0, &bf, ULW_ALPHA)) {
    Log::Warn(L"SettingsWindow: UpdateLayeredWindow 失败 " + LastErrorText());
  }
}

int SettingsWindow::cornerAlphaForTest() const {
  if (!impl_ || !impl_->bits || impl_->bmpW <= 0 || impl_->bmpH <= 0) return -1;
  const uint8_t* px = reinterpret_cast<const uint8_t*>(impl_->bits);
  return (int)px[3];   // BGRA，第 4 字节 = alpha（(0,0) 在圆角外侧）
}

#ifdef MF_WITH_PROBES
bool SettingsWindow::pixelBgraForTest(int x, int y, uint8_t out[4]) const {
  if (!impl_ || !impl_->bits || !out) return false;
  if (x < 0 || y < 0 || x >= impl_->bmpW || y >= impl_->bmpH) return false;
  const uint8_t* px =
      reinterpret_cast<const uint8_t*>(impl_->bits) + ((size_t)y * (size_t)impl_->bmpW + (size_t)x) * 4u;
  out[0] = px[0];
  out[1] = px[1];
  out[2] = px[2];
  out[3] = px[3];
  return true;
}
#endif

bool SettingsWindow::valueRightTrimmedForTest() const {
  // 指针相等 = "当前这块格式确实被设过 trimming"，不是复述某个自维护的布尔
  return impl_ && impl_->fValueRight && impl_->ellipsis &&
         impl_->trimmedFormat == impl_->fValueRight.Get();
}

bool SettingsWindow::SavePngForTest(const std::wstring& path) {
  if (!impl_ || !impl_->bits || widthPx_ <= 0 || heightPx_ <= 0) return false;
  Layout();
  Paint();   // 用**当前值**重画一遍到 DIB
  if (!impl_->bits) return false;

  // D2D 的目标是预乘 alpha，而 WIC 的 32bppBGRA 期望直通 alpha ⇒ 复制一份并反预乘
  const int w = impl_->bmpW, h = impl_->bmpH;
  std::vector<uint8_t> straight((size_t)w * h * 4);
  const uint8_t* src = reinterpret_cast<const uint8_t*>(impl_->bits);
  for (size_t i = 0; i < (size_t)w * h; ++i) {
    const uint8_t a = src[i * 4 + 3];
    if (a == 0) {
      straight[i * 4 + 0] = straight[i * 4 + 1] = straight[i * 4 + 2] = 0;
      straight[i * 4 + 3] = 0;
    } else {
      for (int c = 0; c < 3; ++c) {
        const int v = (int)src[i * 4 + c] * 255 / (int)a;
        straight[i * 4 + c] = (uint8_t)std::min(255, v);
      }
      straight[i * 4 + 3] = a;
    }
  }

  ComPtr<IWICImagingFactory> wic;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(wic.GetAddressOf())))) {
    Log::Error(L"SettingsWindow: WIC 工厂创建失败（PNG 自证不可用）");
    return false;
  }
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> enc;
  ComPtr<IWICBitmapFrameEncode> frame;
  if (FAILED(wic->CreateStream(stream.GetAddressOf())) ||
      FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
      FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.GetAddressOf())) ||
      FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
      FAILED(enc->CreateNewFrame(frame.GetAddressOf(), nullptr))) {
    Log::Error(L"SettingsWindow: PNG 编码器初始化失败");
    return false;
  }
  WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
  if (FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize((UINT)w, (UINT)h)) ||
      FAILED(frame->SetPixelFormat(&fmt)) ||
      FAILED(frame->WritePixels((UINT)h, (UINT)w * 4, (UINT)straight.size(), straight.data())) ||
      FAILED(frame->Commit()) || FAILED(enc->Commit())) {
    Log::Error(L"SettingsWindow: PNG 写入失败 " + path);
    return false;
  }
  Log::Info(L"SettingsWindow: 已导出面板 PNG " + path + L"（" + std::to_wstring(w) + L"x" +
            std::to_wstring(h) + L"）");
  return true;
}

// ---------------------------------------------------------------------------
// 消息
// ---------------------------------------------------------------------------
LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  SettingsWindow* self = nullptr;
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
    self->hwnd_ = hwnd;
  } else {
    self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }
  if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

  switch (msg) {
    case WM_ACTIVATE:
      // 点面板外 = 关闭（与 §6 面板外点击同规则）
      if (self->visible_) {
        if (LOWORD(wp) != WA_INACTIVE) self->dismissOnDeactivate_ = true;
        else if (self->dismissOnDeactivate_) {
          // 托盘交还焦点时可能瞬间失活，实际鼠标点击仍立即关闭。
          const bool opening = GetTickCount64() - self->shownAt_ < 180;
          if (!opening || ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
                            GetAsyncKeyState(VK_MBUTTON)) & 0x8000))
            self->Hide();
        }
      }
      return 0;
    case WM_LBUTTONDOWN: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      int row = -1;
      if (self->HitRow(pt, &row)) {
        self->focusRow_ = row;
        if (self->IsInteractiveControlPoint(row, pt.x)) {
          if (RowKinds()[(size_t)row] == Kind::Slider) {
            self->BeginSliderDrag(row, pt.x);
          } else {
            self->ActivateRow(row, pt.x);
          }
          self->Paint();
          return 0;
        }
        self->Paint();
      }
      POINT ptScreen = pt;
      ClientToScreen(hwnd, &ptScreen);
      self->BeginWindowDrag(ptScreen);
      return 0;
    }
    case WM_MOUSEMOVE:
      if (self->draggingRow_ >= 0) {
        self->ActivateRow(self->draggingRow_, GET_X_LPARAM(lp), /*commit=*/false);
      } else if (self->winDragging_) {
        POINT ptScreen{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd, &ptScreen);
        self->UpdateWindowDrag(ptScreen);
      }
      return 0;
    case WM_LBUTTONUP:
      self->EndSliderDrag();
      self->EndWindowDrag();
      return 0;
    // 2026-11-01：捕获被系统/别的窗口抢走（Alt+Tab、点托盘、任务视图）时也要结束拖动，
    //   否则 `draggingRow_` 残留 ⇒ 下次打开面板鼠标划过即改值。
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
      self->EndSliderDrag();
      self->EndWindowDrag();
      return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
      if (self->HandleKeyDown((UINT)wp)) return 0;
      break;
    // 2026-11-01 补：面板此前没有 DPI 变化处理（KI-260）。跨不同缩放的显示器拖动后，
    //   行矩形/字号全部停留在旧 DPI 的像素值 ⇒ 面板整体偏小、控件命中与绘制一起错位。
    case WM_DPICHANGED: {
      auto* suggested = reinterpret_cast<RECT*>(lp);
      const UINT nd = HIWORD(wp);
      self->dpi_ = nd ? nd : 96;
      self->impl_->ReleaseText();   // 字号按新 dpi 重建
      self->Layout();
      SetWindowPos(hwnd, nullptr, suggested ? suggested->left : 0, suggested ? suggested->top : 0,
                   self->widthPx_, self->heightPx_, SWP_NOZORDER | SWP_NOACTIVATE);
      if (self->winDragging_ && suggested) {
        self->winDragStartPos_ = POINT{suggested->left, suggested->top};
        GetCursorPos(&self->winDragStartScreen_);
      }
      self->Paint();
      return 0;
    }
    case WM_TIMER:
      if (wp == kPaintRetryTimerId) {
        self->CancelPaintRetry();
        if (self->hwnd_) self->Paint();
        return 0;
      }
      break;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(hwnd, &ps);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_DESTROY:
      self->CancelPaintRetry();
      self->hwnd_ = nullptr;
      self->visible_ = false;
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace mf
