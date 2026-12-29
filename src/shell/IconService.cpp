// MacFolder · shell/IconService.cpp
// B2′ 实现。要点：
//  · IShellItemImageFactory::GetImage 直接吃 exe/lnk/文档/UWP 路径（parser 已挂载的 shell 命名空间）
//  · PNG 缓存键 = 路径哈希 + 尺寸 + 源 mtime + 源 size + 目标 .lnk 的 mtime（设计-v4 §7.2）；
//    键不符（源或图标来源变了）→ 重建覆盖
//  · HBITMAP → PNG 走 WIC（主线程 STA，KI-057 已保证 CoInitialize）
//  · 红线④：位图尺寸 > kMaxImageDim 拒绝解码（防御异常源）

#include "shell/IconService.h"
#include <atomic>
#include <cstdint>

#include <shobjidl.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <cstdio>
#include <fstream>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "shell/ShortcutService.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace mf {
namespace {

std::wstring Sha1Lite(const std::wstring& s) {
  // 不是加密哈希：缓存键只需稳定 + 分布均匀。FNV-1a 64 位足够，避免引入加密库。
  unsigned long long h = 1469598103934665603ULL;
  for (wchar_t c : s) {
    h ^= (unsigned long long)(unsigned short)c;
    h *= 1099511628211ULL;
  }
  wchar_t buf[32];
  swprintf_s(buf, L"%016llx", h);
  return buf;
}

#ifdef MF_WITH_PROBES
std::atomic<int> g_networkAttrQueries{0};
#endif

long long FileMtime(const std::wstring& path) {
#ifdef MF_WITH_PROBES
  if (PathIsNetworkPathW(path.c_str())) ++g_networkAttrQueries;
#endif
  WIN32_FILE_ATTRIBUTE_DATA fa{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return 0;
  ULARGE_INTEGER u{fa.ftLastWriteTime.dwLowDateTime, fa.ftLastWriteTime.dwHighDateTime};
  return (long long)u.QuadPart;
}

long long FileSize(const std::wstring& path) {
  WIN32_FILE_ATTRIBUTE_DATA fa{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return 0;
  ULARGE_INTEGER u{fa.nFileSizeLow, fa.nFileSizeHigh};
  return (long long)u.QuadPart;
}

bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
  if (s.size() < suffix.size()) return false;
  return _wcsicmp(s.c_str() + (s.size() - suffix.size()), suffix.c_str()) == 0;
}

std::wstring SanitizeName(const std::wstring& path) {
  // 缓存文件名用键哈希，不需保留原名；这里只做诊断辅助（存一个短的净化原名）
  std::wstring s;
  for (wchar_t c : path) {
    if (iswalnum(c) || c == L'.' || c == L'_') s.push_back(c);
    else s.push_back(L'_');
    if (s.size() >= 24) break;
  }
  return s;
}

struct WicFactoryScope {
  IWICImagingFactory* f = nullptr;
  bool ok = false;
  WicFactoryScope() { ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))); }
  ~WicFactoryScope() { if (f) f->Release(); }
};

bool SaveHbitmapAsPng(HBITMAP hbmp, int w, int h, int maxDim, const std::wstring& pngPath) {
  if (w > kMaxImageDim || h > kMaxImageDim || w <= 0 || h <= 0) {
    Log::Error(L"SaveHbitmapAsPng: 尺寸越界（红线④）: " + std::to_wstring(w) + L"x" + std::to_wstring(h));
    return false;
  }
  WicFactoryScope wic;
  if (!wic.ok || !wic.f) return false;
  IWICBitmap* bmp = nullptr;
  if (FAILED(wic.f->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, &bmp)) || !bmp)
    return false;

  // ---- A4 / KI-198（2026-10-28）：**落盘前按请求尺寸缩小** ----
  //   背景：外壳的 `GetImage` 经常无视请求尺寸、直接给 256×256（jumbo 图标），
  //   于是磁盘上堆的是 256² 的 PNG，而画面上永远只用 `dim`（48 DIP × 2 ≈ 96–120px）
  //   ⇒ 解码、文件缓存、D2D 位图三处都白付 4~5 倍代价（实测 3 文件夹 × 30 项超预算）。
  //   为什么缩在"写盘"这一层：缓存键里已有尺寸，缩完仍然只缓存一份；渲染侧的
  //   `iconCache` 只在同一次运行里按绘制尺寸再缩，两层互不依赖。
  IWICBitmapSource* writeSrc = bmp;
  IWICBitmapScaler* scaler = nullptr;
  if (maxDim > 0 && (w > maxDim || h > maxDim)) {
    int tw = w, th = h;
    if (w >= h) {
      tw = maxDim;
      th = (int)((long long)h * maxDim / w);
    } else {
      th = maxDim;
      tw = (int)((long long)w * maxDim / h);
    }
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    if (SUCCEEDED(wic.f->CreateBitmapScaler(&scaler)) && scaler &&
        SUCCEEDED(scaler->Initialize(bmp, (UINT)tw, (UINT)th, WICBitmapInterpolationModeFant))) {
      writeSrc = scaler;
      w = tw;
      h = th;
    }
  }
  bool ok = false;
  // 2026-10-25（P2）：先写 `.tmp`，成功后再原子改名。旧实现直接写最终缓存名，
  //   编码中途失败会留下半成品；下次 FileExists 命中后永久显示坏图标。
  static std::atomic<uint64_t> seq{0};
  const std::wstring tmpPath = pngPath + L".tmp." + std::to_wstring(GetCurrentProcessId()) +
                               L"." + std::to_wstring(++seq);
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* enc = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  do {
    if (FAILED(wic.f->CreateStream(&stream)) || !stream) break;
    if (FAILED(stream->InitializeFromFilename(tmpPath.c_str(), GENERIC_WRITE))) break;
    if (FAILED(wic.f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || !enc) break;
    if (FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache))) break;
    if (FAILED(enc->CreateNewFrame(&frame, nullptr)) || !frame) break;
    if (FAILED(frame->Initialize(nullptr))) break;
    if (FAILED(frame->SetSize((UINT)w, (UINT)h))) break;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) break;
    if (FAILED(frame->WriteSource(writeSrc, nullptr))) break;
    if (FAILED(frame->Commit())) break;
    if (FAILED(enc->Commit())) break;
    ok = true;
  } while (false);
  if (frame) frame->Release();
  if (enc) enc->Release();
  if (stream) stream->Release();
  if (scaler) scaler->Release();
  bmp->Release();
  if (ok) {
    ok = MoveFileExW(tmpPath.c_str(), pngPath.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
  }
  if (!ok) DeleteFileW(tmpPath.c_str());   // 失败不留半成品
  return ok;
}

}  // namespace

IconService::IconService(std::wstring cacheDir) : cacheDir_(std::move(cacheDir)) {
  if (!cacheDir_.empty()) {
    // 逐级创建（SHCreateDirectoryEx 更省事，但避免依赖顺序问题，手动逐级）
    std::wstring acc;
    for (size_t i = 0; i < cacheDir_.size(); ++i) {
      wchar_t c = cacheDir_[i];
      acc.push_back(c);
      if (c == L'\\' && i > 2) CreateDirectoryW(acc.c_str(), nullptr);
    }
    CreateDirectoryW(cacheDir_.c_str(), nullptr);
  }
}

IconService::~IconService() = default;

std::wstring IconService::CacheKey(const std::wstring& path, int dim, long long srcMtime, long long srcSize,
                                  long long lnkTargetMtime) {
  return Sha1Lite(path + L"|" + std::to_wstring(dim) + L"|" + std::to_wstring(srcMtime) + L"|" +
                  std::to_wstring(srcSize) + L"|" + std::to_wstring(lnkTargetMtime));
}

#ifdef MF_WITH_PROBES
void IconService::ResetNetworkAttrQueriesForTest() { g_networkAttrQueries.store(0); }
int IconService::NetworkAttrQueriesForTest() { return g_networkAttrQueries.load(); }
#endif

IconResult IconService::GetPng(const std::wstring& path, int dim) {
  IconResult r;
  double t0 = NowMs();

  // 2026-10-25（P2）：网络路径的 GetFileAttributes/GetImage 可能把 UI 卡住数秒；
  //   产品不在 UI 线程上对网络项做同步 shell 提取（先显示占用位，等用户本地点开）。
  if (PathIsNetworkPathW(path.c_str())) {
    r.ms = NowMs() - t0;
    Log::Warn(L"IconService: 跳过网络路径图标提取（避免 UI 阻塞）: " + path);
    return r;
  }

  // 设计-v4 §7.2 的键式：路径 + mtime + size + 目标 .lnk 的 mtime。
  // KI-066：原实现只有"路径 + dim + 自身 mtime"，目标换图标不会失效。
  // B14-03：本地 .lnk 若指向网络目标或网络图标路径，同样跳过同步属性查询与提图，避免阻塞 UI 线程。
  long long lnkTargetMtime = 0;
  if (EndsWithNoCase(path, L".lnk")) {
    ShortcutInfo si = ShortcutService{}.Parse(path);
    if ((!si.target.empty() && PathIsNetworkPathW(si.target.c_str())) ||
        (!si.iconPath.empty() && PathIsNetworkPathW(si.iconPath.c_str()))) {
      r.ms = NowMs() - t0;
      Log::Warn(L"IconService: 跳过指向网络路径的快捷方式图标提取（避免 UI 阻塞）: " + path);
      return r;
    }
    if (!si.target.empty()) lnkTargetMtime = FileMtime(si.target);
  }
  std::wstring key = CacheKey(path, dim, FileMtime(path), FileSize(path), lnkTargetMtime);
  std::wstring png = cacheDir_ + L"\\" + key + L"-" + SanitizeName(path) + L".png";
  r.pngPath = png;

  if (FileExists(png) && FileSize(png) > 0) {   // 缓存命中（键含 mtime，源变了键就变，自然重建）
    r.ok = true;
    r.fromCache = true;
    r.ms = NowMs() - t0;
    return r;
  }

  IShellItemImageFactory* fac = nullptr;
  HRESULT hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&fac));
  if (FAILED(hr) || !fac) {
    r.hr = hr;
    r.ms = NowMs() - t0;
    Log::Warn(L"IconService: SHCreateItemFromParsingName 失败 " + HrText(hr) + L" — " + path);
    return r;
  }

  HBITMAP hbmp = nullptr;
  // SIIGBF_ICONONLY：只取图标（不缩略图），缓存与"条目图标"语义一致
  hr = fac->GetImage(SIZE{dim, dim}, SIIGBF_ICONONLY, &hbmp);
  fac->Release();
  if (FAILED(hr) || !hbmp) {
    r.hr = hr;
    r.ms = NowMs() - t0;
    Log::Warn(L"IconService: GetImage 失败 " + HrText(hr) + L" — " + path);
    return r;
  }

  BITMAP bm{};
  GetObjectW(hbmp, sizeof(bm), &bm);
  r.ok = SaveHbitmapAsPng(hbmp, bm.bmWidth, bm.bmHeight, dim, png);
  if (!r.ok) r.hr = E_FAIL;
  DeleteObject(hbmp);
  r.ms = NowMs() - t0;
  return r;
}

}  // namespace mf
