// MacFolder · ui/DesktopBackdrop.cpp
// 见头文件开头的 D77 说明。这里只做三件事：找宿主、抓快照、裁+糊。

#include "ui/DesktopBackdrop.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/Log.h"
#include "ui/Material.h"

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace mf {
namespace {

// 宿主候选：Progman 优先；没有壁纸时 Windows 会把壁纸画在某个 WorkerW 上，
// 其中**不带 SHELLDLL_DefView** 的那个才是壁纸层（带 DefView 的是图标层）。
struct HostCand {
  HWND hwnd = nullptr;
  RECT rect{};
  std::wstring kind;
  bool hasDefView = false;
};

void CollectWorkerW(HWND h, std::vector<HostCand>* out) {
  wchar_t cls[64]{};
  if (!GetClassNameW(h, cls, 64)) return;
  if (lstrcmpiW(cls, L"WorkerW") != 0) return;
  RECT r{};
  if (!GetWindowRect(h, &r)) return;
  if (r.right <= r.left || r.bottom <= r.top) return;
  HostCand c;
  c.hwnd = h;
  c.rect = r;
  c.kind = L"WorkerW";
  c.hasDefView = FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
  out->push_back(c);
}

// PrintWindow 到 BGRA（top-down）。alpha 一律置 255：桌面/宿主是不透明的，
// PrintWindow 的 alpha 通道不可信（C1 探针同口径）。
bool PrintWindowBgra(HWND hwnd, const RECT& rect, std::vector<uint8_t>* bgra, int* ow, int* oh) {
  const int w = rect.right - rect.left;
  const int h = rect.bottom - rect.top;
  if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;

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
    if (dib) DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return false;
  }

  HGDIOBJ old = SelectObject(mem, dib);
  BOOL ok = PrintWindow(hwnd, mem, PW_RENDERFULLCONTENT);
  if (!ok) ok = PrintWindow(hwnd, mem, 0);
  GdiFlush();

  bgra->assign((size_t)w * (size_t)h * 4, 0);
  if (ok) std::memcpy(bgra->data(), bits, bgra->size());
  for (size_t i = 3; i < bgra->size(); i += 4) (*bgra)[i] = 255;

  SelectObject(mem, old);
  DeleteObject(dib);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);

  if (!ok) return false;
  *ow = w;
  *oh = h;
  return true;
}

// 非黑像素比例：用来判定"这个宿主真的画了壁纸"（黑帧是 PrintWindow 的经典失败模式）。
double NonBlackRatio(const std::vector<uint8_t>& bgra) {
  const size_t px = bgra.size() / 4;
  if (px == 0) return 0.0;
  size_t nb = 0;
  for (size_t i = 0; i < px; ++i) {
    const int b = bgra[i * 4 + 0], g = bgra[i * 4 + 1], r = bgra[i * 4 + 2];
    if (r + g + b > 24) ++nb;
  }
  return (double)nb / (double)px;
}

bool TryCapture(const HostCand& c, std::vector<uint8_t>* bgra, int* w, int* h) {
  if (!PrintWindowBgra(c.hwnd, c.rect, bgra, w, h)) return false;
  return NonBlackRatio(*bgra) > 0.02;   // 与 C1 探针同一阈值
}

}  // namespace

HWND FindDesktopHostWindow(std::wstring* kind, RECT* hostRect) {
  std::vector<HostCand> cands;
  HWND progman = FindWindowW(L"Progman", nullptr);
  if (progman) {
    RECT r{};
    if (GetWindowRect(progman, &r) && r.right > r.left && r.bottom > r.top) {
      HostCand c;
      c.hwnd = progman;
      c.rect = r;
      c.kind = L"Progman";
      c.hasDefView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
      cands.push_back(c);
    }
  }
  // WorkerW 的顺序：先不带 DefView 的（那是壁纸层），再其余的。
  std::vector<HostCand> workers;
  EnumWindows(
      [](HWND h, LPARAM lp) -> BOOL {
        CollectWorkerW(h, reinterpret_cast<std::vector<HostCand>*>(lp));
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&workers));
  for (const auto& w : workers) if (!w.hasDefView) cands.push_back(w);
  for (const auto& w : workers) if (w.hasDefView) cands.push_back(w);

  for (const auto& c : cands) {
    std::vector<uint8_t> probe;
    int pw = 0, ph = 0;
    if (!TryCapture(c, &probe, &pw, &ph)) continue;
    if (kind) *kind = c.kind;
    if (hostRect) *hostRect = c.rect;
    return c.hwnd;
  }
  return nullptr;
}

bool CaptureDesktopHost(DesktopBackdropResult* out, std::wstring* err) {
  if (!out) return false;
  out->bgra.clear();
  out->w = out->h = 0;
  out->screenRect = RECT{};
  auto fail = [&](const wchar_t* msg) {
    if (err) *err = msg;
    return false;
  };

  std::wstring kind;
  RECT hostRect{};
  HWND host = FindDesktopHostWindow(&kind, &hostRect);
  if (!host) return fail(L"找不到可用的桌面宿主（Progman / WorkerW 都拿不到非黑快照）");

  HostCand c;
  c.hwnd = host;
  c.rect = hostRect;
  std::vector<uint8_t> full;
  int fw = 0, fh = 0;
  if (!TryCapture(c, &full, &fw, &fh)) return fail(L"宿主 PrintWindow 失败或黑帧");

  out->bgra = std::move(full);
  out->w = fw;
  out->h = fh;
  out->screenRect = hostRect;
  out->hostKind = kind;
  return true;
}

bool CropBlurBackdrop(const DesktopBackdropResult& full, const RECT& cropScreen,
                      float sigmaDip, float saturate, int dpi,
                      DesktopBackdropResult* out, std::wstring* err) {
  if (!out) return false;
  out->bgra.clear();
  out->w = out->h = 0;
  out->screenRect = RECT{};
  if (full.w <= 0 || full.h <= 0 || full.bgra.size() < (size_t)full.w * (size_t)full.h * 4) {
    if (err) *err = L"全屏原图无效";
    return false;
  }

  // 裁剪：把请求的屏幕矩形夹到宿主矩形里（多屏时宿主可能只覆盖主屏）
  RECT want = cropScreen;
  want.left = std::max(want.left, full.screenRect.left);
  want.top = std::max(want.top, full.screenRect.top);
  want.right = std::min(want.right, full.screenRect.right);
  want.bottom = std::min(want.bottom, full.screenRect.bottom);
  if (want.right - want.left < 8 || want.bottom - want.top < 8) {
    if (err) *err = L"请求区域与宿主不相交（或过小）";
    return false;
  }

  const int cw = want.right - want.left;
  const int ch = want.bottom - want.top;
  const int ox = want.left - full.screenRect.left;
  const int oy = want.top - full.screenRect.top;

  std::vector<uint8_t> crop((size_t)cw * (size_t)ch * 4, 0);
  for (int y = 0; y < ch; ++y) {
    const uint8_t* src = full.bgra.data() + ((size_t)(oy + y) * (size_t)full.w + (size_t)ox) * 4;
    std::memcpy(crop.data() + (size_t)y * (size_t)cw * 4, src, (size_t)cw * 4);
  }

  // 模糊：σ(DIP) → px → box blur 半径（BlurBox3 三趟 ≈ 高斯，与 B7a-2 同一实现）
  const int radius = (int)std::lround(std::max(0.0f, sigmaDip) * (float)dpi / 96.0f);
  if (radius > 0) {
    BlurBox3(crop.data(), cw, ch, cw * 4, radius, &out->bgra);   // void：失败靠下面的空判
    if (out->bgra.size() < (size_t)cw * (size_t)ch * 4) {
      if (err) *err = L"BlurBox3 输出为空";
      return false;
    }
    if (saturate != 1.0f) Saturate(out->bgra.data(), cw, ch, cw * 4, saturate);
  } else {
    out->bgra = std::move(crop);
  }

  out->w = cw;
  out->h = ch;
  out->screenRect = want;
  out->hostKind = full.hostKind;
  return true;
}

bool BuildDesktopBackdrop(const RECT& cropScreen, float sigmaDip, float saturate, int dpi,
                          DesktopBackdropResult* out, std::wstring* err) {
  DesktopBackdropResult full;
  if (!CaptureDesktopHost(&full, err)) return false;
  return CropBlurBackdrop(full, cropScreen, sigmaDip, saturate, dpi, out, err);
}

}  // namespace mf
