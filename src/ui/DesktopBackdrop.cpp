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
  HDC mem = screen ? CreateCompatibleDC(screen) : nullptr;
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;   // top-down
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP dib = mem ? CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
  if (!screen || !mem || !dib || !bits) {
    if (dib) DeleteObject(dib);
    if (mem) DeleteDC(mem);
    if (screen) ReleaseDC(nullptr, screen);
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

// 2026-11-01（KI-283）：把"找宿主"与"抓这一张"合并成一次 —— 修前这里为了判"非黑"抓一张
//   整屏，返回后 `CaptureDesktopHost` 又对同一个 HWND/同一个 rect **再抓一遍**，一次刷新
//   白付 40~55ms（自述单次耗时）+ 一遍 230 万像素的非黑扫描。
//   `fullBgra/fw/fh` 非空时把选中的那一张**带出来**给调用方复用（探针路径传 nullptr，
//   行为与旧实现逐值相同）。
namespace {
HWND FindHostInternal(std::wstring* kind, RECT* hostRect, std::vector<uint8_t>* fullBgra, int* fw,
                      int* fh) {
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
    if (fullBgra) *fullBgra = std::move(probe);
    if (fw) *fw = pw;
    if (fh) *fh = ph;
    return c.hwnd;
  }
  return nullptr;
}
}  // namespace

HWND FindDesktopHostWindow(std::wstring* kind, RECT* hostRect) {
  return FindHostInternal(kind, hostRect, nullptr, nullptr, nullptr);
}

// ---- A4 / KI-198（2026-10-28）：全屏原图**降一半**再缓存 ----
//   为什么（实测）：1920×1200 的 BGRA 原图 = **8.8MB**，而它的用途只有"给玻璃当背景采样"——
//   玻璃本来就要把这块背景**模糊 + 饱和化**，半分辨率对观感没有可辨差别
//   （`GlassShader` 的采样用 `bscale = w / screenRect 宽` 早已与分辨率解耦）。
//   实测收益：3 文件夹 × 30 项的工作集从 42.3/51.3MB 降到预算内（KI-198 的收敛条件）。
//   为什么是 2×2 均值而不是最近邻：最近邻在半分辨率下会让壁纸的细纹抖动，
//   而均值等于"再做一次最小盒式滤波"，与后续 blur 同向叠加，观感更稳。
void Downscale2(const std::vector<uint8_t>& src, int sw, int sh, std::vector<uint8_t>* dst,
                int* dw, int* dh) {
  const int w = sw / 2;
  const int h = sh / 2;
  dst->assign((size_t)w * (size_t)h * 4, 0);
  for (int y = 0; y < h; ++y) {
    const uint8_t* r0 = src.data() + ((size_t)(y * 2) * (size_t)sw) * 4;
    const uint8_t* r1 = src.data() + ((size_t)(y * 2 + 1) * (size_t)sw) * 4;
    uint8_t* o = dst->data() + ((size_t)y * (size_t)w) * 4;
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 4; ++c) {
        const int v = (int)r0[(size_t)(x * 2) * 4 + c] + (int)r0[(size_t)(x * 2 + 1) * 4 + c] +
                      (int)r1[(size_t)(x * 2) * 4 + c] + (int)r1[(size_t)(x * 2 + 1) * 4 + c];
        o[(size_t)x * 4 + c] = (uint8_t)(v / 4);
      }
    }
  }
  *dw = w;
  *dh = h;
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
  // 2026-11-01（KI-283）：复用"找宿主"时抓到的那一张（修前这里对同一 HWND 再抓一遍整屏）
  std::vector<uint8_t> full;
  int fw = 0, fh = 0;
  HWND host = FindHostInternal(&kind, &hostRect, &full, &fw, &fh);
  if (!host) return fail(L"找不到可用的桌面宿主（Progman / WorkerW 都拿不到非黑快照）");
  if (full.empty() || fw <= 0 || fh <= 0) return fail(L"宿主 PrintWindow 返回空帧");

  // A4：降到一半（见 Downscale2）。`screenRect` **保持屏幕坐标不变** ——
  //   "这块缓冲区对应屏幕上的哪块矩形"与"缓冲区有多少像素"从此可以不同，
  //   所有消费方都必须按 `w / screenRect 宽` 换算（GlassShader 本来就是这样做的）。
  int ow = fw, oh = fh;
  if (fw >= 512 && fh >= 512) {
    Downscale2(full, fw, fh, &out->bgra, &ow, &oh);
  } else {
    out->bgra = std::move(full);
  }
  out->w = ow;
  out->h = oh;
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
  out->sharpBgra.clear();
  out->sharpW = out->sharpH = 0;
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

  // ---- A4（2026-10-28）：缓冲区可能比屏幕小（降过采样）----
  //   换算因子 s = 缓冲区宽 / 宿主屏幕宽。所有"屏幕坐标 → 缓冲区像素"的换算都乘它，
  //   包括半径（σ 是按屏幕像素算的，在半分辨率缓冲上要一起缩一半，否则会糊一倍）。
  const int hostW = full.screenRect.right - full.screenRect.left;
  const int hostH = full.screenRect.bottom - full.screenRect.top;
  const float s = (hostW > 0) ? ((float)full.w / (float)hostW) : 1.0f;
  const float sy = (hostH > 0) ? ((float)full.h / (float)hostH) : s;

  int cw = (int)std::lround((float)(want.right - want.left) * s);
  int ch = (int)std::lround((float)(want.bottom - want.top) * sy);
  int ox = (int)std::lround((float)(want.left - full.screenRect.left) * s);
  int oy = (int)std::lround((float)(want.top - full.screenRect.top) * sy);
  // 夹进缓冲区（四舍五入可能各多出 1px）
  if (ox < 0) ox = 0;
  if (oy < 0) oy = 0;
  if (ox + cw > full.w) cw = full.w - ox;
  if (oy + ch > full.h) ch = full.h - oy;
  if (cw < 4 || ch < 4) {
    if (err) *err = L"裁剪后尺寸过小（缓冲区与屏幕比例异常）";
    return false;
  }

  std::vector<uint8_t> crop((size_t)cw * (size_t)ch * 4, 0);
  for (int y = 0; y < ch; ++y) {
    const uint8_t* src = full.bgra.data() + ((size_t)(oy + y) * (size_t)full.w + (size_t)ox) * 4;
    std::memcpy(crop.data() + (size_t)y * (size_t)cw * 4, src, (size_t)cw * 4);
  }

  // 模糊：σ(DIP) → px → box blur 半径（BlurBox3 三趟 ≈ 高斯，与 B7a-2 同一实现）
  // 双尺度透镜：边缘折射带使用轻度模糊层（保留壁纸纹理与厚边棱镜光泽），中心使用主模糊层
  const float sigmaClamped = std::max(0.0f, sigmaDip);
  const int radius = (int)std::lround(sigmaClamped * (float)dpi / 96.0f * s);
  if (radius > 0) {
    const float sharpSigmaDip = std::clamp(sigmaClamped * 0.14f, 0.55f, 1.35f);
    const int sharpRadius = (int)std::lround(sharpSigmaDip * (float)dpi / 96.0f * s);
    if (sharpRadius > 0 && sharpRadius < radius) {
      BlurBox3(crop.data(), cw, ch, cw * 4, sharpRadius, &out->sharpBgra);
      if (out->sharpBgra.size() >= (size_t)cw * (size_t)ch * 4) {
        if (saturate != 1.0f) Saturate(out->sharpBgra.data(), cw, ch, cw * 4, saturate);
        out->sharpW = cw;
        out->sharpH = ch;
      } else {
        out->sharpBgra.clear();
      }
    } else {
      // 96 DPI 半分辨率下 sharpRadius 可能归零：直接复用未再模糊的降采样裁剪层作边缘锐层
      out->sharpBgra = crop;
      if (saturate != 1.0f) Saturate(out->sharpBgra.data(), cw, ch, cw * 4, saturate);
      out->sharpW = cw;
      out->sharpH = ch;
    }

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
