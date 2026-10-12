#include "probe/DxgiCapture.h"

#include <cmath>

#include "common/Log.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace mf {
namespace {

// half float → 0..255（够做"是不是某个颜色"的判定）
inline unsigned char HalfToByte(const unsigned char* q) {
  unsigned short hf = (unsigned short)(q[0] | (q[1] << 8));
  unsigned sign = (hf >> 15) & 1;
  unsigned exp = (hf >> 10) & 0x1F;
  unsigned man = hf & 0x3FF;
  float v;
  if (exp == 0) v = ldexpf((float)man, -24);
  else if (exp == 31) v = man ? 1.0f : 0.0f;
  else v = ldexpf((float)(man + 1024), (int)exp - 25);
  if (sign) v = -v;
  int iv = (int)(v * 255.0f + 0.5f);
  if (iv < 0) iv = 0;
  if (iv > 255) iv = 255;
  return (unsigned char)iv;
}

struct Rgb { unsigned char r, g, b; };

inline Rgb ReadPixel(const unsigned char* base, int rowPitch, int x, int y, bool hdr) {
  const unsigned char* p = base + (size_t)y * rowPitch;
  if (hdr) {
    // DXGI_FORMAT_R16G16B16A16_FLOAT 的内存序就是 R,G,B,A（各 16 bit = 2 字节）。
    // ⚠ B1 复检实测：此处原先写成 (R=+4, G=+2, B=+0)，把 R/B 读反了 —— 用纯红窗口
    //   （R=255,G=0,B=0）会读成 R=0,B=255。品红(R=B=255)是对称色，掩盖了这个错误；
    //   duplication 探针的自反馈恰好只用品红，所以归档证据里没暴露。
    return Rgb{HalfToByte(p + x * 8 + 0), HalfToByte(p + x * 8 + 2), HalfToByte(p + x * 8 + 4)};
  }
  // B8G8R8A8_UNORM 的内存序是 B,G,R,A
  return Rgb{p[x * 4 + 2], p[x * 4 + 1], p[x * 4 + 0]};
}

}  // namespace

const wchar_t* DxgiFormatName(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: return L"B8G8R8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return L"R8G8B8A8_UNORM";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return L"R16G16B16A16_FLOAT (HDR)";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return L"R10G10B10A2_UNORM";
    default: return L"其他";
  }
}

DxgiCapture::~DxgiCapture() { Shutdown(); }

void DxgiCapture::Shutdown() {
  if (dup_) { dup_->Release(); dup_ = nullptr; }
  if (output_) { output_->Release(); output_ = nullptr; }
  if (adapter_) { adapter_->Release(); adapter_ = nullptr; }
  if (ctx_) { ctx_->Release(); ctx_ = nullptr; }
  if (dev_) { dev_->Release(); dev_ = nullptr; }
}

bool DxgiCapture::Init() {
  IDXGIFactory1* factory = nullptr;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) || !factory) {
    mf::Log::Error(L"DxgiCapture: CreateDXGIFactory1 失败");
    return false;
  }
  bool ok = false;
  for (UINT a = 0; !ok; ++a) {
    IDXGIAdapter1* adapter = nullptr;
    if (factory->EnumAdapters1(a, &adapter) == DXGI_ERROR_NOT_FOUND) break;
    DXGI_ADAPTER_DESC1 ad{};
    adapter->GetDesc1(&ad);
    for (UINT o = 0; !ok; ++o) {
      IDXGIOutput* output = nullptr;
      if (adapter->EnumOutputs(o, &output) == DXGI_ERROR_NOT_FOUND) break;
      DXGI_OUTPUT_DESC od{};
      output->GetDesc(&od);
      if (!od.AttachedToDesktop) { output->Release(); continue; }

      ID3D11Device* dev = nullptr;
      ID3D11DeviceContext* ctx = nullptr;
      D3D_FEATURE_LEVEL lvl{};
      if (SUCCEEDED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                      D3D11_SDK_VERSION, &dev, &lvl, &ctx))) {
        IDXGIOutput1* o1 = nullptr;
        if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&o1)) && o1) {
          IDXGIOutputDuplication* dup = nullptr;
          if (SUCCEEDED(o1->DuplicateOutput(dev, &dup)) && dup) {
            dup_ = dup;
            dev_ = dev;
            ctx_ = ctx;
            output_ = output;
            adapter_ = adapter;
            adapterName_ = ad.Description;
            outputName_ = od.DeviceName;
            DXGI_OUTDUPL_DESC dd{};
            dup_->GetDesc(&dd);
            outputFormat_ = dd.ModeDesc.Format;
            mf::Log::Info(std::wstring(L"DxgiCapture: adapter=") + adapterName_ + L" output=" +
                          outputName_ + L" " + std::to_wstring(dd.ModeDesc.Width) + L"x" +
                          std::to_wstring(dd.ModeDesc.Height) + L" format=" +
                          DxgiFormatName(outputFormat_));
            ok = true;
            o1->Release();
            factory->Release();
            return true;
          }
          o1->Release();
        }
        ctx->Release();
        dev->Release();
      }
      output->Release();
    }
    adapter->Release();
  }
  factory->Release();
  mf::Log::Error(L"DxgiCapture: 未找到可复制的 output");
  return false;
}

bool DxgiCapture::CaptureToStaging(const RECT& region, ID3D11Texture2D** staging,
                                   D3D11_MAPPED_SUBRESOURCE* map, int* w, int* h, DXGI_FORMAT* fmt) {
  *staging = nullptr;
  if (!dup_ || !dev_ || !ctx_) return false;

  // 重试若干次：AcquireNextFrame 可能超时（屏幕无变化）
  for (int attempt = 0; attempt < 8; ++attempt) {
    DXGI_OUTDUPL_FRAME_INFO fi{};
    IDXGIResource* res = nullptr;
    HRESULT hr = dup_->AcquireNextFrame(400, &fi, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
    if (FAILED(hr)) {
      mf::Log::Error(std::wstring(L"DxgiCapture: AcquireNextFrame 失败 ") + std::to_wstring(hr));
      return false;
    }
    ID3D11Texture2D* src = nullptr;
    if (!res || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src)) || !src) {
      if (res) res->Release();
      dup_->ReleaseFrame();
      continue;
    }
    D3D11_TEXTURE2D_DESC sd{};
    src->GetDesc(&sd);

    int x = region.left, y = region.top;
    int rw = region.right - region.left, rh = region.bottom - region.top;
    if (x < 0) { rw += x; x = 0; }
    if (y < 0) { rh += y; y = 0; }
    if (x + rw > (int)sd.Width) rw = (int)sd.Width - x;
    if (y + rh > (int)sd.Height) rh = (int)sd.Height - y;
    if (rw <= 0 || rh <= 0) {
      src->Release();
      res->Release();
      dup_->ReleaseFrame();
      return false;
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)rw;
    td.Height = (UINT)rh;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = sd.Format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    ID3D11Texture2D* stg = nullptr;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &stg))) {
      src->Release();
      res->Release();
      dup_->ReleaseFrame();
      return false;
    }
    D3D11_BOX box{};
    box.left = (UINT)x;
    box.top = (UINT)y;
    box.front = 0;
    box.right = (UINT)(x + rw);
    box.bottom = (UINT)(y + rh);
    box.back = 1;
    ctx_->CopySubresourceRegion(stg, 0, 0, 0, 0, src, 0, &box);

    if (SUCCEEDED(ctx_->Map(stg, 0, D3D11_MAP_READ, 0, map))) {
      *staging = stg;
      *w = rw;
      *h = rh;
      *fmt = sd.Format;
      src->Release();
      res->Release();
      dup_->ReleaseFrame();
      return true;
    }
    stg->Release();
    src->Release();
    res->Release();
    dup_->ReleaseFrame();
    return false;
  }
  return false;
}

bool DxgiCapture::AcquireOnly() {
  if (!dup_) return false;
  for (int attempt = 0; attempt < 8; ++attempt) {
    DXGI_OUTDUPL_FRAME_INFO fi{};
    IDXGIResource* res = nullptr;
    HRESULT hr = dup_->AcquireNextFrame(400, &fi, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
    if (FAILED(hr)) return false;
    if (res) res->Release();
    dup_->ReleaseFrame();
    return true;
  }
  return false;
}

bool DxgiCapture::SampleRegion(const RECT& region, Sample* out) {
  ID3D11Texture2D* stg = nullptr;
  D3D11_MAPPED_SUBRESOURCE map{};
  int w = 0, h = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  if (!CaptureToStaging(region, &stg, &map, &w, &h, &fmt)) return false;

  const bool hdr = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT);
  const unsigned char* base = (const unsigned char*)map.pData;
  double sr = 0, sg = 0, sb = 0, sl = 0, sl2 = 0;
  int n = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      Rgb c = ReadPixel(base, (int)map.RowPitch, x, y, hdr);
      sr += c.r; sg += c.g; sb += c.b;
      double lum = (c.r * 0.299 + c.g * 0.587 + c.b * 0.114);
      sl += lum;
      sl2 += lum * lum;
      ++n;
    }
  }
  ctx_->Unmap(stg, 0);
  stg->Release();

  if (n == 0) return false;
  out->r = sr / n;
  out->g = sg / n;
  out->b = sb / n;
  double mean = sl / n;
  out->variance = (sl2 / n) - mean * mean;
  out->n = n;
  out->hdr = hdr;
  out->format = fmt;
  return true;
}

bool DxgiCapture::CountMagenta(const RECT& region, int* magentaCount, int* totalCount, RECT* box,
                               DXGI_FORMAT* fmtOut) {
  *magentaCount = 0;
  *totalCount = 0;
  if (box) *box = RECT{INT_MAX, INT_MAX, INT_MIN, INT_MIN};

  ID3D11Texture2D* stg = nullptr;
  D3D11_MAPPED_SUBRESOURCE map{};
  int w = 0, h = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  if (!CaptureToStaging(region, &stg, &map, &w, &h, &fmt)) return false;
  if (fmtOut) *fmtOut = fmt;

  const bool hdr = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT);
  const unsigned char* base = (const unsigned char*)map.pData;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      Rgb c = ReadPixel(base, (int)map.RowPitch, x, y, hdr);
      ++(*totalCount);
      if (c.r >= 240 && c.b >= 240 && c.g <= 24) {
        ++(*magentaCount);
        if (box) {
          int sx = region.left + x, sy = region.top + y;
          if (sx < box->left) box->left = sx;
          if (sy < box->top) box->top = sy;
          if (sx > box->right) box->right = sx;
          if (sy > box->bottom) box->bottom = sy;
        }
      }
    }
  }
  ctx_->Unmap(stg, 0);
  stg->Release();
  return true;
}

bool DxgiCapture::CaptureBgra(const RECT& region, std::vector<unsigned char>* bgra, int* w, int* h) {
  if (!bgra || !w || !h) return false;
  bgra->clear();

  ID3D11Texture2D* stg = nullptr;
  D3D11_MAPPED_SUBRESOURCE map{};
  int rw = 0, rh = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  if (!CaptureToStaging(region, &stg, &map, &rw, &rh, &fmt)) return false;

  const bool hdr = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT);
  const unsigned char* base = (const unsigned char*)map.pData;

  bgra->assign((size_t)rw * rh * 4, 0);
  for (int y = 0; y < rh; ++y) {
    for (int x = 0; x < rw; ++x) {
      Rgb c = ReadPixel(base, (int)map.RowPitch, x, y, hdr);
      size_t o = ((size_t)y * rw + x) * 4;
      (*bgra)[o + 0] = c.b;   // PNG/WIC 用 BGRA8 字节序
      (*bgra)[o + 1] = c.g;
      (*bgra)[o + 2] = c.r;
      (*bgra)[o + 3] = 255;
    }
  }
  ctx_->Unmap(stg, 0);
  stg->Release();

  *w = rw;
  *h = rh;
  return true;
}

void DxgiCapture::NudgeWindow(HWND hwnd) {
  if (!hwnd) return;
  RECT r{};
  GetWindowRect(hwnd, &r);
  // ⚠ 只改位置，**不动 z 序**（SWP_NOZORDER）。
  //   B1 实测教训：对"已挂到桌面层"的子窗口用 HWND_TOPMOST 会让它在 WorkerW 内部
  //   反复换 z 序，抓到的差异其实是 z 序抖动而不是 backdrop 效果。
  SetWindowPos(hwnd, nullptr, r.left + 1, r.top, 0, 0,
               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  Sleep(70);
  SetWindowPos(hwnd, nullptr, r.left, r.top, 0, 0,
               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
  Sleep(110);
}

}  // namespace mf
