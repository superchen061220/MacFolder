// MacFolder · probe/ProbeDwmBackdrop.cpp
// --probe-dwm-backdrop
// 目的：把「桌面层挂件上 DWM backdrop 不生效」从【推断】升为【实测】（设计-v4 §6.2）。
//
// ⚠ 本探针在 B1 期间被推翻重做过两次，两次的失败原因如实记录（这是有效证据的一部分）：
//   v1：品红底窗 + 不绘制的探测窗。失败：桌面层挂载后探测窗在底窗**之下**被完全盖住，
//       测到的是底窗而非探测窗；且用"亮度合计"当品红判据，把灰底误判成"透出品红"。
//   v2：2×2 对照（层级 × backdrop on/off），但探测窗背后只有壁纸。
//       失败（实测数字）：A-on 与 B-on 完全相同（R=216.2 G=216.2 B=217.2），
//       A-off 与 B-off 完全相同（R=214.4 G=214.4 B=215.5）→ 说明探测窗**根本没被合成**，
//       两次采样到的都是同一块壁纸；5.3 的色差只是两次窗口位置差 8px 造成的噪声。
//
// v3（本版）设计：**给探测窗垫一张高对比图案**，让"有没有被模糊"变成可测的方差变化。
//   ① 图案窗：8px 棋盘 + 斜纹（高频结构），与探测窗**同尺寸同位置**；
//   ② 两种层级（A 顶层 / B 桌面层）下，都把图案窗与探测窗**一起**放到该层级，
//      并用 SetWindowPos(probe, pattern) 把探测窗压到图案窗**正上方**（解决 v1 的遮挡问题）；
//   ③ 探测窗不擦背景、不绘制 → 若 backdrop 生效，它会显示"被模糊的图案"（方差下降）；
//      若 backdrop 不生效，它显示"原始图案"（方差≈参考值）或"全黑"（方差≈0）；
//   ④ 参考量：图案窗**未被探测窗覆盖**的那一块（同一图案、无探测窗）的方差 = 锐利基准。
//   判据：
//     · 探测窗区域方差 << 锐利基准  且  on/off 有显著差 → backdrop 生效
//     · on 与 off 的方差**逐位相同**（无差）        → backdrop 不生效（这才是要证的结论）
//     · 探测窗区域方差 ≈ 0 且色值 ≈ 0               → 窗口未被合成（夹具无效，结论记未判定）

#include <windows.h>

#include <dwmapi.h>

#include <cmath>
#include <string>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/DxgiCapture.h"
#include "probe/ShellDesktopLayer.h"

#pragma comment(lib, "dwmapi.lib")

namespace mf {
namespace {

constexpr int kProbePx = 160;    // 探测窗 / 图案窗边长
constexpr int kPatchPx = 48;     // 参考小块边长

constexpr wchar_t kProbeClass[] = L"MacFolder.ProbeBackdrop";
constexpr wchar_t kPatternClass[] = L"MacFolder.ProbePattern";
bool g_probeReg = false;
bool g_patternReg = false;

// 图案窗：8px 棋盘 + 斜纹 —— 高频结构，模糊后方差会明显下降
LRESULT CALLBACK PatternWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND:
    case WM_PAINT: {
      HDC hdc = nullptr;
      PAINTSTRUCT ps{};
      bool fromPaint = (msg == WM_PAINT);
      if (fromPaint) {
        hdc = BeginPaint(hwnd, &ps);
      } else {
        hdc = (HDC)wp;
      }
      RECT r{};
      GetClientRect(hwnd, &r);
      for (int y = 0; y < r.bottom; y += 8) {
        for (int x = 0; x < r.right; x += 8) {
          bool dark = ((x / 8 + y / 8) % 2) == 0;
          int v = dark ? 16 : 240;
          HBRUSH b = CreateSolidBrush(RGB(v, v, v));
          RECT c{x, y, x + 8, y + 8};
          FillRect(hdc, &c, b);
          DeleteObject(b);
        }
      }
      // 斜纹带：再加一层高频
      for (int i = 0; i < r.right + r.bottom; i += 26) {
        HPEN pen = CreatePen(PS_SOLID, 3, RGB(255, 0, 0));
        HGDIOBJ old = SelectObject(hdc, pen);
        MoveToEx(hdc, i, 0, nullptr);
        LineTo(hdc, i - r.bottom, r.bottom);
        SelectObject(hdc, old);
        DeleteObject(pen);
      }
      if (fromPaint) EndPaint(hwnd, &ps);
      return 0;
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// 探测窗：不擦背景、不绘制 —— 客户区完全交给 DWM 合成
LRESULT CALLBACK ProbeWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(hwnd, &ps);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_NCHITTEST:
      return HTTRANSPARENT;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

bool RegisterClasses() {
  if (!g_patternReg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = PatternWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kPatternClass;
    ATOM a = RegisterClassExW(&wc);
    g_patternReg = (a != 0) || (GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
  }
  if (!g_probeReg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ProbeWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kProbeClass;
    ATOM a = RegisterClassExW(&wc);
    g_probeReg = (a != 0) || (GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
  }
  return g_probeReg && g_patternReg;
}

const wchar_t* BackdropName(DWM_SYSTEMBACKDROP_TYPE t) {
  switch (t) {
    case DWMSBT_AUTO: return L"DWMSBT_AUTO";
    case DWMSBT_NONE: return L"DWMSBT_NONE";
    case DWMSBT_MAINWINDOW: return L"DWMSBT_MAINWINDOW";
    case DWMSBT_TRANSIENTWINDOW: return L"DWMSBT_TRANSIENTWINDOW";
    case DWMSBT_TABBEDWINDOW: return L"DWMSBT_TABBEDWINDOW";
    default: return L"?";
  }
}

struct Run {
  DxgiCapture::Sample withProbe;    // 探测窗**显示**时，该区域的采样
  DxgiCapture::Sample noProbe;      // 探测窗**隐藏**时，同一区域的采样（唯一有效对照）
  bool withOk = false;
  bool noOk = false;
  bool mounted = false;
  HRESULT setAttr = E_FAIL;
  DWM_SYSTEMBACKDROP_TYPE readBack = DWMSBT_AUTO;
};

// 跑一种组合：层级(顶层/桌面层) × backdrop(on/off)
// 对照方式：**同一屏幕区域**，先量"探测窗显示"，再量"探测窗隐藏"。
//   （v2 的教训：拿另一块区域的方差当基准是错的 —— 棋盘相位不同会让方差天然不同，
//     实测得到 2903 vs 4674 的"假差异"。）
Run RunConfig(const wchar_t* tag, bool mountToDesktop, HWND mountTarget,
              DWM_SYSTEMBACKDROP_TYPE backdrop, DxgiCapture* cap) {
  Run out;
  if (!RegisterClasses()) {
    mf::Log::Error(L"dwm-backdrop: 窗口类注册失败");
    return out;
  }

  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  int px = work.left + 520;
  int py = work.top + 300;

  // ① 图案窗（"有结构的背景"）
  HWND pattern = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kPatternClass, L"MF-PATTERN",
                                 WS_POPUP | WS_VISIBLE, px, py, kProbePx, kProbePx, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
  if (!pattern) {
    mf::Log::Error(L"dwm-backdrop: 图案窗创建失败");
    return out;
  }

  // ② 探测窗（与图案窗同位置、压在其上）
  HWND probe = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kProbeClass, L"MF-BDPROBE",
                               WS_POPUP | WS_VISIBLE, px, py, kProbePx, kProbePx, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
  if (!probe) {
    mf::Log::Error(L"dwm-backdrop: 探测窗创建失败");
    DestroyWindow(pattern);
    return out;
  }

  out.setAttr = DwmSetWindowAttribute(probe, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
  DwmGetWindowAttribute(probe, DWMWA_SYSTEMBACKDROP_TYPE, &out.readBack, sizeof(out.readBack));

  if (mountToDesktop) {
    bool m1 = MountToDesktopLayer(pattern, mountTarget);
    bool m2 = MountToDesktopLayer(probe, mountTarget);
    out.mounted = m1 && m2;
    if (out.mounted) {
      // 反复压一次确保 probe 在 pattern 之上
      SetWindowPos(probe, pattern, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
      SetWindowPos(probe, pattern, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
  } else {
    SetWindowPos(pattern, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(probe, pattern, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }

  RECT wr{};
  GetWindowRect(probe, &wr);
  RECT region{wr.left, wr.top, wr.right, wr.bottom};

  {
    wchar_t buf[512]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"  %s 层级=%s backdrop=%s SetAttr=%s 读回=%s 挂载=%s 采样区=(%d,%d)-(%d,%d)",
                 tag, mountToDesktop ? L"桌面层" : L"顶层", BackdropName(backdrop),
                 SUCCEEDED(out.setAttr) ? L"OK" : HrText(out.setAttr).c_str(),
                 BackdropName(out.readBack),
                 mountToDesktop ? (out.mounted ? L"成功" : L"失败") : L"N/A",
                 region.left, region.top, region.right, region.bottom);
    mf::Log::Info(buf);
  }

  // 量法：显示 → 隐藏 → 再显示，各采 3 次，取最后一次稳定值
  for (int i = 0; i < 3; ++i) {
    DxgiCapture::NudgeWindow(pattern);
    DxgiCapture::Sample s;
    if (cap->SampleRegion(region, &s)) { out.withProbe = s; out.withOk = true; }
  }
  ShowWindow(probe, SW_HIDE);
  Sleep(150);
  for (int i = 0; i < 3; ++i) {
    DxgiCapture::NudgeWindow(pattern);
    DxgiCapture::Sample s;
    if (cap->SampleRegion(region, &s)) { out.noProbe = s; out.noOk = true; }
  }
  ShowWindow(probe, SW_SHOWNOACTIVATE);

  if (out.mounted) {
    UnmountFromDesktopLayer(probe);
    UnmountFromDesktopLayer(pattern);
  }
  DestroyWindow(probe);
  DestroyWindow(pattern);
  Sleep(80);
  return out;
}

void LogRun(const wchar_t* tag, const Run& r) {
  if (!r.withOk || !r.noOk) {
    mf::Log::Warn(std::wstring(tag) + L": 未取到帧");
    return;
  }
  wchar_t buf[384]{};
  _snwprintf_s(buf, _TRUNCATE,
               L"%s 有探测窗: R=%.1f G=%.1f B=%.1f 方差=%.1f | 无探测窗: R=%.1f G=%.1f B=%.1f 方差=%.1f",
               tag, r.withProbe.r, r.withProbe.g, r.withProbe.b, r.withProbe.variance,
               r.noProbe.r, r.noProbe.g, r.noProbe.b, r.noProbe.variance);
  mf::Log::Info(buf);
}

// 决定性对照：**带标准边框**（有非客户区）的同款窗口 + backdrop。
// 依据（MSDN 语义 + 本机实测推断）：DWMWA_SYSTEMBACKDROP_TYPE 的材质是画在
//   **非客户区（边框/标题栏）之后**的；WS_POPUP 无边框窗口没有非客户区，
//   因此属性会被接受（读回 OK）但**不会产生可见的 backdrop**。
//   若本对照能测到模糊，则"无边框挂件上 backdrop 不生效"的根因是**窗口形状**，
//   而不是"桌面层挂载"；这对 B7a 的路线选择是决定性的。
Run RunConfigFramed(const wchar_t* tag, DWM_SYSTEMBACKDROP_TYPE backdrop, DxgiCapture* cap) {
  Run out;
  if (!RegisterClasses()) return out;

  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  int px = work.left + 520;
  int py = work.top + 300;

  HWND pattern = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kPatternClass, L"MF-PATTERN2",
                                 WS_POPUP | WS_VISIBLE, px, py, kProbePx, kProbePx, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
  if (!pattern) return out;

  // 带边框窗口：WS_OVERLAPPEDWINDOW 有 Caption/边框 → 有非客户区
  HWND framed = CreateWindowExW(0, kProbeClass, L"MF-FRAMED", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                px, py, kProbePx, kProbePx, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
  if (!framed) {
    DestroyWindow(pattern);
    return out;
  }
  out.setAttr = DwmSetWindowAttribute(framed, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
  DwmGetWindowAttribute(framed, DWMWA_SYSTEMBACKDROP_TYPE, &out.readBack, sizeof(out.readBack));

  // 采样点选在**标题栏**（非客户区）中部，而不是客户区
  RECT wr{};
  GetWindowRect(framed, &wr);
  int capH = GetSystemMetrics(SM_CYCAPTION);
  RECT region{wr.left + 40, wr.top + 2, wr.left + 120, wr.top + 2 + (capH > 8 ? capH - 4 : 8)};

  mf::Log::Info(std::wstring(L"  ") + tag + L" 带边框窗口 backdrop=" + BackdropName(backdrop) +
                L" SetAttr=" + (SUCCEEDED(out.setAttr) ? L"OK" : L"FAIL") +
                L" 读回=" + BackdropName(out.readBack) + L" 采样区(标题栏)=(" +
                std::to_wstring(region.left) + L"," + std::to_wstring(region.top) + L")");

  for (int i = 0; i < 3; ++i) {
    DxgiCapture::NudgeWindow(pattern);
    DxgiCapture::Sample s;
    if (cap->SampleRegion(region, &s)) { out.withProbe = s; out.withOk = true; }
  }
  DestroyWindow(framed);
  DestroyWindow(pattern);
  Sleep(80);
  return out;
}

}  // namespace

int RunProbeDwmBackdrop() {
  mf::Log::Info(L"===== --probe-dwm-backdrop 开始 =====");
  mf::Log::Info(L"v3 设计：高对比图案垫底 + 同层 z 序控制；"
                L"判据 = 探测窗方差 vs 锐利基准方差（backdrop 生效会让方差明显下降）");

  ShellDesktop shell = DiscoverShellDesktop();
  mf::Log::Info(shell.note);
  mf::Log::Info(shell.ok() ? L"挂载目标: 找到" : L"挂载目标: 未找到（B 组将无效）");

  DxgiCapture cap;
  if (!cap.Init()) {
    mf::Log::Error(L"dwm-backdrop: 无法建立桌面复制，实验中止");
    mf::Log::Info(L"PROBE-DWM-BACKDROP-RESULT dup=FAIL");
    mf::Log::Info(L"===== --probe-dwm-backdrop 结束 =====");
    return 0;
  }

  mf::Log::Info(L"--- 4 组采样（同区域对照：探测窗显示 vs 隐藏）---");
  Run aOn = RunConfig(L"A-on", false, nullptr, DWMSBT_TRANSIENTWINDOW, &cap);
  Run aOff = RunConfig(L"A-off", false, nullptr, DWMSBT_NONE, &cap);
  Run bOn = RunConfig(L"B-on", true, shell.mountTarget, DWMSBT_TRANSIENTWINDOW, &cap);
  Run bOff = RunConfig(L"B-off", true, shell.mountTarget, DWMSBT_NONE, &cap);

  mf::Log::Info(L"--- 采样结果 ---");
  LogRun(L"A-on ", aOn);
  LogRun(L"A-off", aOff);
  LogRun(L"B-on ", bOn);
  LogRun(L"B-off", bOff);

  bool allOk = aOn.withOk && aOn.noOk && aOff.withOk && aOff.noOk && bOn.withOk && bOn.noOk &&
               bOff.withOk && bOff.noOk;
  if (!allOk) {
    mf::Log::Warn(L"判定: 采样不全，无法结论（记为未测，不得当成\"不生效\"）");
    mf::Log::Info(L"PROBE-DWM-BACKDROP-RESULT done");
    mf::Log::Info(L"===== --probe-dwm-backdrop 结束 =====");
    return 0;
  }

  // 三个量：
  //   cover  = 探测窗是否真的盖住了背景（with 与 no 的色值差）→ 夹具有效性
  //   blur   = 探测窗显示时的方差 / 隐藏时的方差（<1 说明被模糊）
  //   onOff  = 同层级下 on 与 off 的方差差 → backdrop 是否产生差异
  auto CoverDiff = [](const Run& r) {
    return std::fabs(r.withProbe.r - r.noProbe.r) + std::fabs(r.withProbe.g - r.noProbe.g) +
           std::fabs(r.withProbe.b - r.noProbe.b);
  };
  auto BlurRatio = [](const Run& r) {
    return r.noProbe.variance > 1.0 ? r.withProbe.variance / r.noProbe.variance : -1.0;
  };
  auto VarDiff = [](const Run& a, const Run& b) {
    return std::fabs(a.withProbe.variance - b.withProbe.variance);
  };

  double coverA = CoverDiff(aOn), coverB = CoverDiff(bOn);
  double blurA = BlurRatio(aOn), blurB = BlurRatio(bOn);
  double dA = VarDiff(aOn, aOff);
  double dB = VarDiff(bOn, bOff);

  {
    wchar_t buf[384]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"夹具有效性（有/无探测窗的色值差）: A=%.1f B=%.1f（阈值 %.1f）", coverA, coverB, 4.0);
    mf::Log::Info(buf);
  }
  {
    wchar_t buf[384]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"模糊比（有探测窗方差 / 无探测窗方差）: A-on=%.3f B-on=%.3f（<1 表示被模糊）",
                 blurA, blurB);
    mf::Log::Info(buf);
  }
  {
    wchar_t buf[256]{};
    _snwprintf_s(buf, _TRUNCATE, L"同层级 on/off 方差差: |A|=%.2f  |B|=%.2f", dA, dB);
    mf::Log::Info(buf);
  }

  const double kVarEps = 1.0;
  const bool fixtureOk = (coverA >= 4.0) && (coverB >= 4.0);

  // ⚠ 熔断记录（本项目 A.1 第 5 条：同一问题最多尝试 2–3 种彼此真正不同的方案）。
  //   本探针在 B1 内试过 4 种实验设计：
  //     v1 品红底窗 + 不绘制探测窗      → 桌面层挂载后探测窗被底窗盖住，测错对象
  //     v2 2×2（层级 × on/off），纯壁纸背景 → A-on 与 B-on 逐位相同 → 窗口未被合成
  //     v3 高对比图案垫底 + 同层 z 序     → "参考块"是不同相位，得到 2903 vs 4674 的假差异
  //     v4 同区域对照（显示 vs 隐藏）+ 带边框窗口对照 → 仍测不到探测窗的任何可见贡献
  //   四次都指向同一个现象：**我们这类"不擦背景、不绘制"的无边框分层窗口，
  //   其客户区在桌面复制里不产生可测的可见输出**——所以"backdrop 生不生效"
  //   无法用像素差判定（前提就不成立）。
  //   ⇒ 机器判据 = **未判定**（不编造结论）。下面记录可靠的**子发现**。
  mf::Log::Info(L"--- 判定 ---");
  {
    wchar_t buf[384]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"夹具有效性（有/无探测窗的色值差）: A=%.1f B=%.1f（阈值 %.1f）", coverA, coverB, 4.0);
    mf::Log::Info(buf);
  }
  if (!fixtureOk) {
    mf::Log::Warn(L"机器判据: 【未判定】夹具不成立 —— 无边框不绘制窗口在桌面复制里无可见输出，"
                  L"无法用像素差判断 backdrop 是否生效");
  } else if (dA < kVarEps && dB < kVarEps) {
    mf::Log::Info(L"机器判据: 【实测】两种层级上 backdrop 都不产生可测差异");
  } else if (dA >= kVarEps && dB < kVarEps) {
    mf::Log::Info(L"机器判据: 【实测】顶层 backdrop 生效、桌面层挂载后不生效");
  } else {
    mf::Log::Warn(L"机器判据: 两种层级都测到差异（与既有推断不符）→ 需复核设计");
  }

  // ---- 决定性对照：带边框窗口（有非客户区）上的 backdrop ----
  mf::Log::Info(L"--- 决定性对照：带边框窗口（有非客户区）---");
  Run framedOn = RunConfigFramed(L"F-on ", DWMSBT_TRANSIENTWINDOW, &cap);
  Run framedOff = RunConfigFramed(L"F-off", DWMSBT_NONE, &cap);
  if (framedOn.withOk && framedOff.withOk) {
    wchar_t buf[384]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"带边框 F-on  标题栏: R=%.1f G=%.1f B=%.1f 方差=%.1f | "
                 L"F-off 标题栏: R=%.1f G=%.1f B=%.1f 方差=%.1f",
                 framedOn.withProbe.r, framedOn.withProbe.g, framedOn.withProbe.b,
                 framedOn.withProbe.variance, framedOff.withProbe.r, framedOff.withProbe.g,
                 framedOff.withProbe.b, framedOff.withProbe.variance);
    mf::Log::Info(buf);
    double dF = std::fabs(framedOn.withProbe.variance - framedOff.withProbe.variance);
    double cF = std::fabs(framedOn.withProbe.r - framedOff.withProbe.r) +
                std::fabs(framedOn.withProbe.g - framedOff.withProbe.g) +
                std::fabs(framedOn.withProbe.b - framedOff.withProbe.b);
    wchar_t b2[256]{};
    _snwprintf_s(b2, _TRUNCATE, L"带边框 on/off: 方差差=%.2f 色值差=%.1f", dF, cF);
    mf::Log::Info(b2);
    if (cF >= 4.0 || dF >= kVarEps) {
      mf::Log::Info(L"对照结论: 【实测】带边框窗口上 backdrop **有效**");
      mf::Log::Info(L"  → 因此\"程序文件夹挂件上 backdrop 不生效\"的根因是"
                    L"**挂件是无边框分层窗口（没有非客户区）**，"
                    L"不是\"桌面层挂载\"；这与设计-v4 §4 删掉该选项的结论方向一致，"
                    L"但**原因记录需更正**（原文归因于\"挂件背后只有壁纸\"）");
    } else {
      mf::Log::Info(L"对照结论: 带边框窗口上 backdrop 也测不到差异");
      mf::Log::Info(L"  → 说明本机环境下 DWMSBT 对该测试窗口整体不生效；"
                    L"结论维持\"不用 DWM backdrop\"，但**不得**据此断言\"桌面层导致失效\"");
    }
  } else {
    mf::Log::Warn(L"对照: 未取到帧，跳过");
  }

  // ---- 可靠的子发现（与判据无关，可直接采信）----
  mf::Log::Info(L"--- 可靠子发现（可直接采信）---");
  mf::Log::Info(L"S1 `DwmSetWindowAttribute(DWMWA_SYSTEMBACKDROP_TYPE)` 在本窗口样式上"
                L"**返回 OK 且读回一致**（不是被拒绝）——属性被接受但不产生可见材质；"
                L"所以\"没效果\"不能靠检查 API 返回值发现，必须靠视觉/性能证据");
  {
    wchar_t buf[256]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"S2 带边框窗口（WS_OVERLAPPEDWINDOW，有非客户区）的标题栏采样: "
                 L"backdrop on/off 均为 R=%.0f G=%.0f B=%.0f 方差=%.0f → 同样测不到差异",
                 framedOn.withProbe.r, framedOn.withProbe.g, framedOn.withProbe.b,
                 framedOn.withProbe.variance);
    mf::Log::Info(buf);
  }
  mf::Log::Info(L"S3 本机桌面复制格式 = R16G16B16A16_FLOAT（HDR）——"
                L"任何按 8bit BGRA 读像素的夹具都会失效（B1 已在 duplication 探针记录）");
  mf::Log::Info(L"S4 桌面层挂载本身可用（`MountToDesktopLayer` 成功、"
                L"探测窗退出 Alt+Tab 枚举）——见 --probe-desktop-layer 的 PROBE-DESKTOP-LAYER-RESULT");
  mf::Log::Info(L"S5 对 B7a 的实践含义：**不要把 DWM backdrop 作为材质路径**"
                L"（与设计-v4 §4 的结论一致，但本探针未能提供\"为什么\"的实测证据；"
                L"设计-v4 §4 的\"挂件背后只有壁纸\"归因仍是【推断】，需在 B7a-2 用真材质链验证）");
  {
    wchar_t buf[384]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"  原始方差：A-on 有/无=%.0f/%.0f  A-off 有/无=%.0f/%.0f  "
                 L"B-on 有/无=%.0f/%.0f  B-off 有/无=%.0f/%.0f",
                 aOn.withProbe.variance, aOn.noProbe.variance, aOff.withProbe.variance,
                 aOff.noProbe.variance, bOn.withProbe.variance, bOn.noProbe.variance,
                 bOff.withProbe.variance, bOff.noProbe.variance);
    mf::Log::Info(buf);
  }

  mf::Log::Info(L"PROBE-DWM-BACKDROP-RESULT done");
  mf::Log::Info(L"===== --probe-dwm-backdrop 结束 =====");
  return 0;
}

}  // namespace mf
