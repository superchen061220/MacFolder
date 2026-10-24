// MacFolder · probe/ProbeDcompShow.cpp
// ============================================================================
// G1 · DComp **可见性证明**（D64 遗留门禁，2026-10-23 重开 GPU 玻璃批次的第一仗）。
//
// 背景：D64（2026-10-22）真机切 NOREDIRECTIONBITMAP + DComp 后窗口不可见，产品退回 ULW。
//   当时留下的门槛：在用"独立探针 + 桌面实拍"证明像素真的上屏之前，不许再切。
//
// 做法：开一个带 WS_EX_NOREDIRECTIONBITMAP 的裸窗，CompositionHost 呈现一张
//   「四象限实色 + 圆角透明边」的图案，然后用 **DXGI duplication 实拍屏幕**，
//   逐点核对：象限中心 = 我们给的预乘色；圆角外（alpha=0）= 桌面（不是我们的色）。
//   全过 = DComp 呈现链路（surface 上传 + DWM 合成 + 逐像素 alpha）全部证明有效。
// ============================================================================

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "common/Log.h"
#include "probe/Probes.h"
#include "probe/DxgiCapture.h"
#include "probe/ShotCapture.h"
#include "ui/CompositionHost.h"

namespace mf {

namespace {

// 图案：240×180，四象限实色，圆角 26 外 alpha=0（预乘：透明处 RGBA 全 0）
constexpr int kW = 240;
constexpr int kH = 180;
constexpr int kRadius = 26;

struct Rgb {
  uint8_t b, g, r, a;
};

Rgb QuadColor(int qx, int qy) {
  // 预乘 BGRA（alpha=255 时预乘 = 原色）
  if (qx == 0 && qy == 0) return {0x20, 0x40, 0xE8, 0xFF};   // 左上：暖红
  if (qx == 1 && qy == 0) return {0x30, 0xD0, 0x50, 0xFF};   // 右上：绿
  if (qx == 0 && qy == 1) return {0xE8, 0x60, 0x20, 0xFF};   // 左下：蓝
  return {0x10, 0xE0, 0xE8, 0xFF};                            // 右下：黄
}

bool InsideRounded(int x, int y) {
  // 逐角判：距各自圆角圆心 ≤ r；边内区域恒真
  const int cx = (x < kW / 2) ? kRadius : kW - 1 - kRadius;
  const int cy = (y < kH / 2) ? kRadius : kH - 1 - kRadius;
  const bool cornerX = (x < kRadius) || (x >= kW - kRadius);
  const bool cornerY = (y < kRadius) || (y >= kH - kRadius);
  if (cornerX && cornerY) {
    const int dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= kRadius * kRadius;
  }
  return true;
}

std::vector<uint8_t> MakePattern() {
  std::vector<uint8_t> px((size_t)kW * kH * 4, 0);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      uint8_t* p = px.data() + ((size_t)y * kW + x) * 4;
      if (!InsideRounded(x, y)) continue;   // 预乘 alpha=0 ⇒ RGB 也必须 0
      const Rgb c = QuadColor(x < kW / 2 ? 0 : 1, y < kH / 2 ? 0 : 1);
      p[0] = c.b;
      p[1] = c.g;
      p[2] = c.r;
      p[3] = c.a;
    }
  }
  return px;
}

bool Near(uint8_t got, uint8_t want) { return std::abs((int)got - (int)want) <= 10; }

// 实测口径（2026-10-23，G1）：本机 duplication 输出为**线性光字节被当 sRGB 读**
//   （屏上 = 内容^2.2；品红 255/0 是不动点所以旧探针没暴露）。
//   ⇒ 上屏判定接受两种对应：精确一致，或逐通道 = want^2.2（±10）。
bool ChannelOk(uint8_t got, uint8_t want) {
  if (Near(got, want)) return true;
  const double lin = std::pow((double)want / 255.0, 2.2) * 255.0;
  return std::abs((int)got - (int)(lin + 0.5)) <= 10;
}
bool ColorsCorrespond(const uint8_t* got, const Rgb& want) {
  return ChannelOk(got[0], want.b) && ChannelOk(got[1], want.g) && ChannelOk(got[2], want.r);
}

int CheckRuns = 0;

// 桌面静止时新建的 duplication 首帧可能是黑的（无更新不送内容帧）——
//   B7a-1 的帧泵手法：4×4 小窗现闪，逼 DWM 合成出新帧。
void PumpDesktop() {
  HWND p = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"MF_DcompShow", L"", WS_POPUP,
                           8, 8, 4, 4, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (p) {
    ShowWindow(p, SW_SHOWNOACTIVATE);
    Sleep(120);
    DestroyWindow(p);
  }
  Sleep(120);
}

// 抓屏仪式 = duplication 探针的同款纪律（2026-10-23 实测教训）：
//   ① 新建 duplication 的**首帧可能是黑的**（无更新不送内容帧）⇒ 先 AcquireOnly 丢一帧；
//   ② 每次抓之前泵一下桌面（4×4 小窗现闪）逼出新帧；
//   ③ 全黑帧当无效，重试。
bool CaptureUntilNonBlack(DxgiCapture& cap, const RECT& region, std::vector<uint8_t>* shot,
                          int* sw, int* sh, int tries = 8) {
  cap.AcquireOnly();                       // 丢首帧（可能是黑帧）
  for (int i = 0; i < tries; ++i) {
    PumpDesktop();
    int w = 0, h = 0;
    std::vector<uint8_t> b;
    if (cap.CaptureBgra(region, &b, &w, &h)) {
      unsigned char mx = 0;
      for (size_t k = 0; k + 3 < b.size(); k += 4) {
        if (b[k] > mx) mx = b[k];
        if (b[k + 1] > mx) mx = b[k + 1];
        if (b[k + 2] > mx) mx = b[k + 2];
      }
      *shot = std::move(b);
      *sw = w;
      *sh = h;
      if (mx > 0) return true;             // 非全黑 = 有效帧
      Log::Info(L"[dcomp-show] 全黑帧，泵后重试");
    }
  }
  return false;
}

void Check(bool ok, const wchar_t* what, const std::wstring& detail = L"") {
  ++CheckRuns;
  Log::Info(std::wstring(ok ? L"[dcomp-show] PASS " : L"[dcomp-show] FAIL ") + what +
            (detail.empty() ? L"" : (L"  " + detail)));
}

}  // namespace

int RunProbeDcompShow(const std::wstring& outDir) {
  const wchar_t* kCls = L"MF_DcompShow";
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kCls;
  RegisterClassW(&wc);

  // ⚠ NOREDIRECTIONBITMAP 必须在**创建时**就带上（后补不可靠）
  const POINT origin{320, 260};
  HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                              kCls, L"dcomp-show", WS_POPUP, origin.x, origin.y, kW, kH,
                              nullptr, nullptr, wc.hInstance, nullptr);
  if (!hwnd) {
    Log::Error(L"[dcomp-show] FAIL 建窗失败");
    return 1;
  }
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);

  // 抓屏会话（整个探针共用一个 duplication 实例；每轮 pump + 丢首帧仪式见 helper）
  DxgiCapture cap;
  Check(cap.Init(), L"DxgiCapture::Init");

  // 对照 A：窗口出现**前**同位置的桌面基线（判断"桌面本来是不是黑的"）
  {
    RECT base{origin.x - 8, origin.y - 8, origin.x + kW + 8, origin.y + kH + 8};
    std::vector<uint8_t> b; int bw = 0, bh = 0;
    if (CaptureUntilNonBlack(cap, base, &b, &bw, &bh)) {
      unsigned long long sum = 0;
      for (size_t i = 0; i + 3 < b.size(); i += 4) sum += b[i] + b[i + 1] + b[i + 2];
      Log::Info(L"[dcomp-show] 基线桌面平均亮度=" +
                std::to_wstring(sum / (unsigned long long)(b.size() / 4)));
    } else {
      Log::Info(L"[dcomp-show] 基线抓屏失败");
    }
  }

  // 决定性实验：Host Init **之前**抓一次屏 —— 区分"抓屏对黑帧敏感"vs"Host 设备干扰 duplication"
  {
    RECT pre{origin.x + kW + 400, origin.y, origin.x + kW + 400 + 64, origin.y + 64};
    std::vector<uint8_t> b;
    int w = 0, h = 0;
    const bool ok = CaptureUntilNonBlack(cap, pre, &b, &w, &h, 3);
    Log::Info(std::wstring(L"[dcomp-show] Host 前抓屏: ") + (ok ? L"非黑（抓屏系统正常）" : L"仍全黑"));
  }

  CompositionHost host;
  std::wstring err;
  Check(host.Init(hwnd, &err), L"CompositionHost::Init", err);
  if (!host.ready()) {
    DestroyWindow(hwnd);
    return 1;
  }

  Log::Info(L"[dcomp-show] 痕迹：图案生成前");
  const std::vector<uint8_t> pattern = MakePattern();
  Log::Info(L"[dcomp-show] 痕迹：图案生成后，进入 PresentContent");
  const bool presentOk = host.PresentContent(pattern.data(), kW, kH);
  Log::Info(L"[dcomp-show] 痕迹：PresentContent 返回");
  Check(presentOk, L"PresentContent", host.lastError());

  // 给 DWM 合成留时间（Commit 是异步的）
  Sleep(500);

  // ---- 桌面实拍（DXGI duplication，能拍到 DComp 窗口）----
  RECT region{origin.x - 8, origin.y - 8, origin.x + kW + 8, origin.y + kH + 8};
  std::vector<uint8_t> shot;
  int sw = 0, sh = 0;
  const bool got = CaptureUntilNonBlack(cap, region, &shot, &sw, &sh);
  Check(got && sw == kW + 16 && sh == kH + 16, L"实拍尺寸",
        got ? (std::to_wstring(sw) + L"x" + std::to_wstring(sh)) : L"抓屏失败");

  int failures = 0;
  auto at = [&](int x, int y) -> const uint8_t* {
    const int lx = x - region.left, ly = y - region.top;
    return shot.data() + ((size_t)ly * sw + lx) * 4;
  };
  auto expectQuad = [&](int qx, int qy, const wchar_t* name) {
    const int wx = origin.x + (qx ? kW * 3 / 4 : kW / 4);
    const int wy = origin.y + (qy ? kH * 3 / 4 : kH / 4);
    const uint8_t* p = at(wx, wy);
    const Rgb c = QuadColor(qx, qy);
    const bool ok = ColorsCorrespond(p, c) && p[3] == 0xFF;
    std::wstring det = L"got bgra=" + std::to_wstring(p[0]) + L"," + std::to_wstring(p[1]) +
                       L"," + std::to_wstring(p[2]) + L"," + std::to_wstring(p[3]);
    Check(ok, name, det);
    if (!ok) ++failures;
  };
  if (got) {
    expectQuad(0, 0, L"左上象限上屏");
    expectQuad(1, 0, L"右上象限上屏");
    expectQuad(0, 1, L"左下象限上屏");
    expectQuad(1, 1, L"右下象限上屏");
    // 圆角外（alpha=0）——不该有任何一象限的实色（逐像素 alpha 生效的证明）
    const uint8_t* p = at(origin.x + 6, origin.y + 6);
    const bool transparentOk =
        !(ColorsCorrespond(p, QuadColor(0, 0)) || ColorsCorrespond(p, QuadColor(1, 0)) ||
          ColorsCorrespond(p, QuadColor(0, 1)) || ColorsCorrespond(p, QuadColor(1, 1)));
    Check(transparentOk, L"圆角外透出桌面（逐像素 alpha）",
          L"got bgra=" + std::to_wstring(p[0]) + L"," + std::to_wstring(p[1]) + L"," +
              std::to_wstring(p[2]));
    if (!transparentOk) ++failures;
  } else {
    failures += 5;
  }

  // 对照 B：同尺寸参考区（窗口右边 400px 外）—— 证明抓屏本身没坏
  {
    RECT ref{origin.x + kW + 400, origin.y, origin.x + kW + 400 + kW, origin.y + kH};
    std::vector<uint8_t> r; int rw = 0, rh = 0;
    if (CaptureUntilNonBlack(cap, ref, &r, &rw, &rh)) {
      unsigned long long sum = 0;
      for (size_t i = 0; i + 3 < r.size(); i += 4) sum += r[i] + r[i + 1] + r[i + 2];
      Log::Info(L"[dcomp-show] 参考区平均亮度=" +
                std::to_wstring(sum / (unsigned long long)(r.size() / 4)));
    }
  }

  // ---- 对照实验：同一图案走 ULW 分层窗 —— 隔离"DComp 合成暗"vs"抓屏暗" ----
  {
    const POINT ul{origin.x, origin.y + kH + 40};
    HWND ulw = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                               kCls, L"ulw", WS_POPUP, ul.x, ul.y, kW, kH,
                               nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(ulw, SW_SHOWNOACTIVATE);
    HDC scr = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(scr);
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = kW;
    bi.bV5Height = -kH;          // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(scr, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old0 = SelectObject(mem, dib);
    if (bits) memcpy(bits, pattern.data(), pattern.size());
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    POINT z{0, 0};
    SIZE sz{kW, kH};
    UpdateLayeredWindow(ulw, scr, nullptr, &sz, mem, &z, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old0);
    DeleteDC(mem);
    DeleteObject(dib);
    ReleaseDC(nullptr, scr);
    Sleep(300);

    RECT ulRegion{ul.x, ul.y, ul.x + kW, ul.y + kH};
    std::vector<uint8_t> ub;
    int uw = 0, uh = 0;
    if (CaptureUntilNonBlack(cap, ulRegion, &ub, &uw, &uh)) {
      const uint8_t* p = ub.data() + ((size_t)(kH / 4) * uw + kW / 4) * 4;
      const Rgb c = QuadColor(0, 0);
      const bool ok = ColorsCorrespond(p, c);
      Check(ok, L"ULW 对照：同一图案颜色正确",
            L"got bgra=" + std::to_wstring(p[0]) + L"," + std::to_wstring(p[1]) + L"," +
                std::to_wstring(p[2]));
    } else {
      Check(false, L"ULW 对照：抓屏失败");
    }
    DestroyWindow(ulw);
  }

  // 证据 PNG
  std::wstring pngErr;
  const std::wstring png = outDir + L"\\dcomp-show.png";
  if (got) WriteBgraToPng(shot, sw, sh, png, &pngErr);

  DestroyWindow(hwnd);
  UnregisterClassW(kCls, wc.hInstance);

  Log::Info(L"[dcomp-show] 完成 checks=" + std::to_wstring(CheckRuns) +
            L" fail=" + std::to_wstring(failures) +
            (got ? (L" 证据=" + png) : L""));
  return failures == 0 ? 0 : 1;
}

}  // namespace mf
