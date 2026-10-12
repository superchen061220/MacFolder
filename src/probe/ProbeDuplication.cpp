// MacFolder · probe/ProbeDuplication.cpp
// --probe-duplication
// 设计-v4 §6.2：抓帧成功率 / 目标格式 / 每帧 AcquireNextFrame 延迟 / 多屏与 HDR 返回值 /
//               WDA_EXCLUDEFROMCAPTURE 自反馈。
//
// 自反馈用**真正的 A/B 对照**（B1 首版踩过的坑已修，见 DxgiCapture.h 的注释）：
//   A 组：品红标记窗 + 无 affinity   → 必须能拍到（证明夹具有效）
//   B 组：同窗口 + WDA_EXCLUDEFROMCAPTURE → 必须拍不到（证明排除生效）
//   强制桌面变化（挪窗 1px）避免拿到陈旧帧；多帧取"品红最多"的一帧。

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <cmath>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/DxgiCapture.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace mf {
namespace {

constexpr int kMarkerSize = 96;
constexpr int kFramesToSample = 10;

constexpr wchar_t kMarkerClass[] = L"MacFolder.ProbeMarker";
bool g_markerClass = false;

LRESULT CALLBACK MarkerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND: {
      RECT r{};
      GetClientRect(hwnd, &r);
      HBRUSH b = CreateSolidBrush(RGB(255, 0, 255));   // 品红：桌面里极少见
      FillRect((HDC)wp, &r, b);
      DeleteObject(b);
      return 1;
    }
    case WM_PAINT: {
      // 只靠 WM_ERASEBKGND 不够（B1 实测），WM_PAINT 里也画一次
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hwnd, &ps);
      RECT r{};
      GetClientRect(hwnd, &r);
      HBRUSH b = CreateSolidBrush(RGB(255, 0, 255));
      FillRect(hdc, &r, b);
      DeleteObject(b);
      EndPaint(hwnd, &ps);
      return 0;
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND CreateMarkerWindow(int x, int y) {
  if (!g_markerClass) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = MarkerWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kMarkerClass;
    g_markerClass = (RegisterClassExW(&wc) != 0) || (GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
  }
  // 不用 WS_EX_NOACTIVATE：该样式下窗口可能完全不参与合成，抓帧取不到内容（B1 实测）。
  // 尺寸小、短寿命（<2s）、不注入任何输入。
  HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, kMarkerClass, L"MF-MARKER",
                           WS_POPUP | WS_VISIBLE, x, y, kMarkerSize, kMarkerSize, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  if (h) {
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
  }
  return h;
}

}  // namespace

int RunProbeDuplication() {
  mf::Log::Info(L"===== --probe-duplication 开始 =====");

  DxgiCapture cap;
  if (!cap.Init()) {
    mf::Log::Error(L"未找到可复制的 output");
    mf::Log::Info(L"PROBE-DUPLICATION-RESULT dup=FAIL (duplicate)");
    mf::Log::Info(L"===== --probe-duplication 结束 =====");
    return 0;
  }
  mf::Log::Info(std::wstring(L"output format=") + DxgiFormatName(cap.outputFormat()) +
                (cap.outputFormat() == DXGI_FORMAT_R16G16B16A16_FLOAT
                     ? L"（HDR：像素读取已按 16bit float 分支）"
                     : L"（SDR：按 8bit BGRA 读取）"));

  // ---- 每帧延迟采样（分两段量，B7a-1 需要知道预算花在哪）----
  //   说明：AcquireNextFrame 只送"有变化"的帧；桌面静止时多为超时，属正常。
  //   段一 = 仅取帧（AcquireNextFrame + ReleaseFrame）；段二 = 取帧 + 区域拷贝 + GPU→CPU 回读。
  double aMin = 1e9, aMax = 0, aSum = 0;
  int aOk = 0, aTimeout = 0;
  RECT tiny{0, 0, 64, 64};
  for (int i = 0; i < kFramesToSample; ++i) {
    double t0 = mf::NowMs();
    bool got = cap.AcquireOnly();
    double dt = mf::NowMs() - t0;
    if (!got) { ++aTimeout; continue; }
    ++aOk;
    aSum += dt;
    if (dt < aMin) aMin = dt;
    if (dt > aMax) aMax = dt;
  }
  {
    wchar_t buf[320]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"段一 · 仅取帧（AcquireNextFrame+ReleaseFrame）: ok=%d timeout=%d avg=%.1fms min=%.1fms max=%.1fms",
                 aOk, aTimeout, aOk ? aSum / aOk : 0.0, aOk ? aMin : 0.0, aOk ? aMax : 0.0);
    mf::Log::Info(buf);
  }

  double tMin = 1e9, tMax = 0, tSum = 0;
  int ok = 0, timeout = 0;
  for (int i = 0; i < kFramesToSample; ++i) {
    double t0 = mf::NowMs();
    DxgiCapture::Sample s;
    bool got = cap.SampleRegion(tiny, &s);
    double dt = mf::NowMs() - t0;
    if (!got) { ++timeout; continue; }
    ++ok;
    tSum += dt;
    if (dt < tMin) tMin = dt;
    if (dt > tMax) tMax = dt;
  }
  {
    wchar_t buf[360]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"段二 · 取帧+拷贝+回读 64×64（含 GPU→CPU 同步）: ok=%d timeout=%d avg=%.1fms min=%.1fms max=%.1fms",
                 ok, timeout, ok ? tSum / ok : 0.0, ok ? tMin : 0.0, ok ? tMax : 0.0);
    mf::Log::Info(buf);
  }
  mf::Log::Info(L"解读：段二远大于段一 → 开销在 **GPU→CPU 回读**，不在抓帧本身；"
                L"产品端若效果链全程留在 GPU（不回读），成本结构与此不同（B7a-1 据此定架构）");

  // ---- 自反馈 A/B 对照 ----
  mf::Log::Info(L"--- 自反馈 A/B 对照 ---");
  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  int mx = work.left + 400;
  int my = work.top + 300;
  HWND marker = CreateMarkerWindow(mx, my);
  if (!marker) {
    mf::Log::Error(L"自反馈: 标记窗创建失败，跳过 A/B 对照");
  } else {
    RECT wr{};
    GetWindowRect(marker, &wr);
    RECT region{wr.left, wr.top, wr.right, wr.bottom};
    {
      wchar_t buf[256]{};
      _snwprintf_s(buf, _TRUNCATE, L"标记窗: 请求=(%d,%d) 真实矩形=(%d,%d)-(%d,%d) visible=%d",
                   mx, my, wr.left, wr.top, wr.right, wr.bottom, IsWindowVisible(marker) ? 1 : 0);
      mf::Log::Info(buf);
    }

    // A 组：无 affinity
    int magA = 0, totA = 0;
    DXGI_FORMAT fmtA = DXGI_FORMAT_UNKNOWN;
    RECT boxA{};
    for (int i = 0; i < 10; ++i) {
      DxgiCapture::NudgeWindow(marker);
      int m = 0, t = 0;
      RECT bx{};
      DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
      if (cap.CountMagenta(region, &m, &t, &bx, &f)) {
        if (m > magA) { magA = m; totA = t; boxA = bx; fmtA = f; }
      }
    }
    {
      wchar_t buf[256]{};
      _snwprintf_s(buf, _TRUNCATE, L"A 组（无 affinity）: 品红像素 %d / %d  format=%s", magA, totA,
                   DxgiFormatName(fmtA));
      mf::Log::Info(buf);
    }
    if (magA > 0) {
      wchar_t buf[192]{};
      _snwprintf_s(buf, _TRUNCATE, L"A 组品红包围盒=(%d,%d)-(%d,%d)", boxA.left, boxA.top, boxA.right,
                   boxA.bottom);
      mf::Log::Info(buf);
    }

    // B 组：WDA_EXCLUDEFROMCAPTURE
    BOOL aff = SetWindowDisplayAffinity(marker, WDA_EXCLUDEFROMCAPTURE);
    mf::Log::Info(std::wstring(L"SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)=") +
                  (aff ? L"成功" : (L"失败 err=" + std::to_wstring(GetLastError()))));

    int magB = 0, totB = 0;
    RECT boxB{};
    DXGI_FORMAT fmtB = DXGI_FORMAT_UNKNOWN;
    for (int i = 0; i < 10; ++i) {
      DxgiCapture::NudgeWindow(marker);
      int m = 0, t = 0;
      RECT bx{};
      DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
      if (cap.CountMagenta(region, &m, &t, &bx, &f)) {
        if (m > magB) { magB = m; totB = t; boxB = bx; fmtB = f; }
      }
    }
    {
      wchar_t buf[256]{};
      _snwprintf_s(buf, _TRUNCATE, L"B 组（WDA_EXCLUDEFROMCAPTURE）: 品红像素 %d / %d", magB, totB);
      mf::Log::Info(buf);
    }

    // 判定
    if (magA > 0 && magB == 0) {
      mf::Log::Info(L"自反馈判定: PASS（A 组能拍到、B 组排除了 → 排除生效）");
    } else if (magA == 0) {
      mf::Log::Warn(L"自反馈判定: 夹具无效（A 组也没拍到品红）→ 结论不可信，需人工复核");
    } else {
      wchar_t buf[256]{};
      _snwprintf_s(buf, _TRUNCATE,
                   L"自反馈判定: WARN（B 组仍拍到 %d 个品红像素，包围盒=(%d,%d)-(%d,%d)）"
                   L"→ WDA_EXCLUDEFROMCAPTURE 未完全排除",
                   magB, boxB.left, boxB.top, boxB.right, boxB.bottom);
      mf::Log::Warn(buf);
    }

    SetWindowDisplayAffinity(marker, WDA_NONE);
    DestroyWindow(marker);
    mf::Log::Info(L"标记窗已销毁");
  }

  mf::Log::Info(std::wstring(L"PROBE-DUPLICATION-RESULT dup=PASS frames_ok=") + std::to_wstring(ok) +
                L" timeout=" + std::to_wstring(timeout) + L" avg_ms=" +
                std::to_wstring(ok ? (unsigned)(tSum / ok) : 0));
  mf::Log::Info(L"===== --probe-duplication 结束 =====");
  return 0;
}

}  // namespace mf
