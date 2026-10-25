// MacFolder · probe/ProbeDesktopSnapshot.cpp
// C1 探针（2026-10-25）：**桌面宿主快照**是否可作为“面板背后的背景”源。
//
// 背景问题（见 known-issues §81 / D74）：
//   · 整屏抓取（DXGI/BitBlt）包含本窗口，要拿到“背后”就必须 WDA 排除自己；
//     一旦排除，用户的截图/录屏里窗口也消失（D74 明令禁止）。
//   · 本挂件是 owner=Progman、浮在桌面图标之上的顶层窗；它背后只有“壁纸+图标”，
//     没有别的应用窗（那些在更上层）。因此可以只抓**桌面宿主窗口**：
//       PrintWindow(Progman / WorkerW, PW_RENDERFULLCONTENT)
//     宿主只画它自己的内容（壁纸+图标），不包含我们的顶层窗 —— 不需要 WDA。
//
// 本探针要证明四件事（全部机器可判）：
//   ① PrintWindow 不是黑帧（非黑像素比例 / 平均亮度）；
//   ② 输出里**没有**我们放的品红标记窗（owner=Progman，模拟挂件）；
//   ③ 同一时刻 BitBlt 整屏**能**看到该标记（证明标记真的在屏上，不是没显示）；
//   ④ 记录显示器/宿主窗口矩阵（多屏时不靠猜）。
//
// 退出码：0 = ①②③ 全过；2 = 任一失败（并落盘黑帧/对照图，便于归因）。
// 纪律：只读屏幕像素；自建标记窗在探针结束时销毁；不注入键鼠、不动他人窗口。

#include "probe/Probes.h"
#include "probe/ShotCapture.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "common/Log.h"

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace mf {
namespace {

struct Shot {
  int w = 0;
  int h = 0;
  std::vector<unsigned char> bgra;   // top-down, BGRA8
};

struct Analysis {
  size_t total = 0;
  size_t nonBlack = 0;
  size_t magenta = 0;
  double meanLuma = 0.0;
};

Analysis Analyze(const Shot& s) {
  Analysis a;
  a.total = (size_t)s.w * (size_t)s.h;
  if (a.total == 0 || s.bgra.size() < a.total * 4) return a;
  uint64_t sum = 0;
  for (size_t i = 0; i < a.total; ++i) {
    const unsigned char b = s.bgra[i * 4 + 0];
    const unsigned char g = s.bgra[i * 4 + 1];
    const unsigned char r = s.bgra[i * 4 + 2];
    const int luma = (r * 299 + g * 587 + b * 114) / 1000;
    sum += (uint64_t)luma;
    if (r + g + b > 24) ++a.nonBlack;
    if (r > 200 && g < 70 && b > 200) ++a.magenta;   // 标记色 #FF00FF
  }
  a.meanLuma = (double)sum / (double)a.total;
  return a;
}

bool SaveShot(const Shot& s, const std::wstring& path, std::wstring* err) {
  if (s.w <= 0 || s.h <= 0 || s.bgra.empty()) return false;
  return WriteBgraToPng(s.bgra, s.w, s.h, path, err);
}

// 把窗口自身渲染进 DIB。先试 PW_RENDERFULLCONTENT，失败再退回 0。
bool CaptureWindowPrint(HWND hwnd, Shot* out, DWORD* usedFlags, std::wstring* err) {
  out->w = out->h = 0;
  out->bgra.clear();
  RECT r{};
  if (!GetWindowRect(hwnd, &r)) {
    if (err) *err = L"GetWindowRect 失败";
    return false;
  }
  const int w = r.right - r.left;
  const int h = r.bottom - r.top;
  if (w <= 0 || h <= 0 || w > 16000 || h > 16000) {
    if (err) *err = L"窗口尺寸非法";
    return false;
  }

  HDC screen = GetDC(nullptr);
  HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;   // top-down
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!dib || !bits) {
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (err) *err = L"CreateDIBSection 失败";
    return false;
  }

  HGDIOBJ old = SelectObject(mem, dib);
  BOOL ok = PrintWindow(hwnd, mem, PW_RENDERFULLCONTENT);
  DWORD flags = PW_RENDERFULLCONTENT;
  if (!ok) {
    ok = PrintWindow(hwnd, mem, 0);
    flags = 0;
  }
  GdiFlush();

  out->w = w;
  out->h = h;
  out->bgra.assign((size_t)w * (size_t)h * 4, 0);
  std::memcpy(out->bgra.data(), bits, out->bgra.size());
  // PrintWindow 的 alpha 不可靠；桌面/宿主是不透明的。
  for (size_t i = 3; i < out->bgra.size(); i += 4) out->bgra[i] = 255;

  SelectObject(mem, old);
  DeleteObject(dib);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);

  if (usedFlags) *usedFlags = flags;
  if (!ok && err) *err = L"PrintWindow 返回 FALSE";
  return ok;
}

// 整屏 BitBlt：用来证明标记窗确实在屏上（包含 layered / topmost）。
bool CaptureScreenRect(const RECT& r, Shot* out, std::wstring* err) {
  const int w = r.right - r.left;
  const int h = r.bottom - r.top;
  if (w <= 0 || h <= 0) {
    if (err) *err = L"区域非法";
    return false;
  }
  HDC screen = GetDC(nullptr);
  HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!dib || !bits) {
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (err) *err = L"CreateDIBSection 失败";
    return false;
  }
  HGDIOBJ old = SelectObject(mem, dib);
  const BOOL ok = BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
  GdiFlush();
  out->w = w;
  out->h = h;
  out->bgra.assign((size_t)w * (size_t)h * 4, 0);
  std::memcpy(out->bgra.data(), bits, out->bgra.size());
  for (size_t i = 3; i < out->bgra.size(); i += 4) out->bgra[i] = 255;
  SelectObject(mem, old);
  DeleteObject(dib);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  if (!ok && err) *err = L"BitBlt 失败";
  return ok != FALSE;
}

constexpr COLORREF kMarkerColor = RGB(255, 0, 255);
HBRUSH g_markerBrush = nullptr;

LRESULT CALLBACK MarkerProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(h, &ps);
      RECT rc{};
      GetClientRect(h, &rc);
      FillRect(dc, &rc, g_markerBrush ? g_markerBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
      EndPaint(h, &ps);
      return 0;
    }
    case WM_NCHITTEST:
      return HTTRANSPARENT;
    default:
      return DefWindowProcW(h, msg, wp, lp);
  }
}

HWND CreateMarker(HWND owner, const RECT& r) {
  const HINSTANCE inst = GetModuleHandleW(nullptr);
  WNDCLASSW wc{};
  wc.lpfnWndProc = MarkerProc;
  wc.hInstance = inst;
  wc.lpszClassName = L"MacFolderSnapshotMarker";
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  RegisterClassW(&wc);   // 已注册时返回 0，无害

  if (!g_markerBrush) g_markerBrush = CreateSolidBrush(kMarkerColor);
  return CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
      L"MacFolderSnapshotMarker", L"snapshot-marker",
      WS_POPUP | WS_VISIBLE,
      r.left, r.top, r.right - r.left, r.bottom - r.top,
      owner, nullptr, inst, nullptr);
}

struct HostInfo {
  HWND hwnd = nullptr;
  std::wstring kind;
  bool hasDefView = false;
  RECT rect{};
};

BOOL CALLBACK CollectWorkers(HWND h, LPARAM lp) {
  auto* hosts = reinterpret_cast<std::vector<HostInfo>*>(lp);
  wchar_t cls[64]{};
  GetClassNameW(h, cls, 64);
  if (lstrcmpiW(cls, L"WorkerW") != 0) return TRUE;
  RECT r{};
  if (!GetWindowRect(h, &r)) return TRUE;
  if (r.right <= r.left || r.bottom <= r.top) return TRUE;
  HostInfo info;
  info.hwnd = h;
  info.kind = L"WorkerW";
  info.rect = r;
  info.hasDefView = FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
  hosts->push_back(info);
  return TRUE;
}

std::wstring RectText(const RECT& r) {
  return std::to_wstring(r.left) + L"," + std::to_wstring(r.top) + L"," +
         std::to_wstring(r.right) + L"," + std::to_wstring(r.bottom);
}

}  // namespace

int RunProbeDesktopSnapshot(const std::wstring& outDir) {
  const std::wstring dir = outDir.empty() ? L"snapshot-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);

  std::ofstream report;
  const std::wstring reportPath = dir + L"\\report.txt";
  report.open(reportPath, std::ios::binary | std::ios::trunc);
  auto line = [&](const std::wstring& s) {
    Log::Info(L"desktop-snapshot: " + s);
    if (report.is_open()) {
      // report.txt 只写 ASCII（数值/布尔），避免编码争议
      std::string a;
      a.reserve(s.size());
      for (wchar_t c : s) a.push_back(c < 128 ? (char)c : '?');
      report << a << "\n";
    }
  };

  line(L"=== desktop host snapshot probe (C1) ===");

  // ---- 显示器矩阵 ----
  struct MonInfo { RECT r; bool primary; };
  std::vector<MonInfo> mons;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* v = reinterpret_cast<std::vector<MonInfo>*>(lp);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hm, &mi)) {
          MonInfo m;
          m.r = mi.rcMonitor;
          m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
          v->push_back(m);
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&mons));
  line(L"monitors=" + std::to_wstring((int)mons.size()));
  for (size_t i = 0; i < mons.size(); ++i) {
    line(L"  monitor[" + std::to_wstring((int)i) + L"] rect=" + RectText(mons[i].r) +
         (mons[i].primary ? L" primary" : L""));
  }

  // ---- 宿主窗口 ----
  std::vector<HostInfo> hosts;
  HWND progman = FindWindowW(L"Progman", nullptr);
  if (progman) {
    RECT r{};
    if (GetWindowRect(progman, &r) && r.right > r.left && r.bottom > r.top) {
      HostInfo h;
      h.hwnd = progman;
      h.kind = L"Progman";
      h.rect = r;
      h.hasDefView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
      hosts.push_back(h);
    }
  }
  EnumWindows(CollectWorkers, reinterpret_cast<LPARAM>(&hosts));
  line(L"hosts=" + std::to_wstring((int)hosts.size()));
  for (size_t i = 0; i < hosts.size(); ++i) {
    line(L"  host[" + std::to_wstring((int)i) + L"] " + hosts[i].kind +
         L" rect=" + RectText(hosts[i].rect) +
         (hosts[i].hasDefView ? L" DefView=1" : L" DefView=0"));
  }

  if (hosts.empty()) {
    line(L"FAIL: 找不到 Progman / WorkerW");
    return 2;
  }

  // ---- 1) 宿主 PrintWindow ----
  bool anyUsable = false;
  double bestNonBlack = 0.0;
  std::wstring bestName;
  for (size_t i = 0; i < hosts.size(); ++i) {
    Shot shot;
    DWORD flags = 0;
    std::wstring err;
    const bool ok = CaptureWindowPrint(hosts[i].hwnd, &shot, &flags, &err);
    const Analysis a = Analyze(shot);
    const std::wstring base = (hosts[i].kind == L"Progman" ? L"progman" : L"workerw-" + std::to_wstring((int)i));
    const std::wstring png = dir + L"\\" + base + L"-printwindow.png";
    std::wstring werr;
    const bool saved = ok && SaveShot(shot, png, &werr);
    line(base + L" print=" + (ok ? L"1" : L"0") + L" flags=" + std::to_wstring(flags) +
         L" size=" + std::to_wstring(shot.w) + L"x" + std::to_wstring(shot.h) +
         L" nonblack=" + std::to_wstring((int)(a.nonBlack * 1000 / std::max<size_t>(1, a.total))) + L"/1000" +
         L" mean=" + std::to_wstring((int)(a.meanLuma + 0.5)) +
         L" saved=" + (saved ? L"1" : L"0"));
    if (!saved && !werr.empty()) line(L"  save-err: " + werr);
    const double ratio = a.total ? (double)a.nonBlack / (double)a.total : 0.0;
    if (ok && ratio > bestNonBlack) {
      bestNonBlack = ratio;
      bestName = base;
    }
    if (ok && ratio > 0.02) anyUsable = true;
  }

  // ---- 2) 标记窗：owner=Progman（模拟挂件）----
  RECT monRect{0, 0, 800, 600};
  for (const auto& m : mons) {
    if (m.primary) { monRect = m.r; break; }
  }
  RECT markerRect{};
  markerRect.left = monRect.left + (monRect.right - monRect.left) / 2 - 120;
  markerRect.top = monRect.top + (monRect.bottom - monRect.top) / 2 - 70;
  markerRect.right = markerRect.left + 240;
  markerRect.bottom = markerRect.top + 140;

  HWND marker = CreateMarker(progman, markerRect);
  bool markerPrintClean = false;
  size_t markerScreenMagenta = 0;
  if (!marker) {
    line(L"FAIL: 标记窗创建失败");
  } else {
    ShowWindow(marker, SW_SHOWNOACTIVATE);
    UpdateWindow(marker);
    SetWindowPos(marker, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Sleep(350);   // 等 DWM 合成

    if (progman) {
      Shot before;
      DWORD f1 = 0, f2 = 0;
      std::wstring e1, e2;
      if (CaptureWindowPrint(progman, &before, &f1, &e1)) {
        const Analysis a0 = Analyze(before);
        line(L"progman-before-marker nonblack=" +
             std::to_wstring((int)(a0.nonBlack * 1000 / std::max<size_t>(1, a0.total))) + L"/1000");
      }
      Shot with;
      if (CaptureWindowPrint(progman, &with, &f2, &e2)) {
        const Analysis a1 = Analyze(with);
        markerPrintClean = (a1.magenta == 0);
        line(L"progman-with-marker magenta=" + std::to_wstring((int)a1.magenta) +
             L" nonblack=" + std::to_wstring((int)(a1.nonBlack * 1000 / std::max<size_t>(1, a1.total))) + L"/1000");
        std::wstring we;
        SaveShot(with, dir + L"\\progman-printwindow-with-marker.png", &we);
      } else {
        line(L"FAIL: 标记态 PrintWindow 失败 " + e2);
      }
    }

    // BitBlt 对照：标记必须在屏上
    Shot screenShot;
    std::wstring se;
    if (CaptureScreenRect(markerRect, &screenShot, &se)) {
      const Analysis a2 = Analyze(screenShot);
      markerScreenMagenta = a2.magenta;
      std::wstring we;
      SaveShot(screenShot, dir + L"\\marker-blt.png", &we);
      line(L"marker-blt magenta=" + std::to_wstring((int)a2.magenta));
    } else {
      line(L"FAIL: 标记 BitBlt 失败 " + se);
    }

    ShowWindow(marker, SW_HIDE);
    DestroyWindow(marker);
  }

  if (g_markerBrush) {
    DeleteObject(g_markerBrush);
    g_markerBrush = nullptr;
  }

  // ---- 判定 ----
  const bool passPrint = anyUsable;
  const bool passMarker = markerPrintClean && markerScreenMagenta > 100;
  const bool pass = passPrint && passMarker;
  line(std::wstring(L"best-host=") + bestName + L" nonblack=" +
       std::to_wstring((int)(bestNonBlack * 1000)) + L"/1000");
  line(std::wstring(L"verdict=") + (pass ? L"PASS" : L"FAIL") +
       L" print=" + (passPrint ? L"1" : L"0") +
       L" marker-excluded=" + (markerPrintClean ? L"1" : L"0") +
       L" marker-on-screen=" + (markerScreenMagenta > 100 ? L"1" : L"0"));
  line(L"output=" + dir);

  if (report.is_open()) report.close();
  return pass ? 0 : 2;
}

}  // namespace mf
