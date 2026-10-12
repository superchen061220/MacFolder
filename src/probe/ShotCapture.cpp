#include "probe/ShotCapture.h"

#include <shlobj_core.h>   // SHCreateDirectoryExW
#include <shlwapi.h>
#include <wincodec.h>

#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "probe/DxgiCapture.h"

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace mf {
namespace {

// 让 PNG 编码器把一帧 BGRA8 写盘
bool EncodePng(const std::vector<unsigned char>& bgra, int w, int h, const std::wstring& path,
               std::wstring* err) {
  IWICImagingFactory* fac = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&fac));
  if (FAILED(hr) || !fac) {
    if (err) *err = L"CoCreateInstance(WICImagingFactory) 失败 " + HrText(hr);
    return false;
  }

  IWICStream* stream = nullptr;
  IWICBitmapEncoder* enc = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  IPropertyBag2* props = nullptr;
  bool ok = false;

  do {
    if (FAILED(fac->CreateStream(&stream))) { if (err) *err = L"CreateStream 失败"; break; }
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
      if (err) *err = L"InitializeFromFilename 失败（路径不可写？）";
      break;
    }
    if (FAILED(fac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) {
      if (err) *err = L"CreateEncoder(PNG) 失败";
      break;
    }
    if (FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache))) {
      if (err) *err = L"Encoder::Initialize 失败";
      break;
    }
    if (FAILED(enc->CreateNewFrame(&frame, &props))) {
      if (err) *err = L"CreateNewFrame 失败";
      break;
    }
    if (FAILED(frame->Initialize(props))) { if (err) *err = L"Frame::Initialize 失败"; break; }
    if (FAILED(frame->SetSize((UINT)w, (UINT)h))) { if (err) *err = L"SetSize 失败"; break; }

    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&pf))) { if (err) *err = L"SetPixelFormat 失败"; break; }
    if (!IsEqualGUID(pf, GUID_WICPixelFormat32bppBGRA)) {
      if (err) *err = L"编码器不接受 32bppBGRA 像素格式";
      break;
    }

    const UINT stride = (UINT)w * 4;
    const UINT bytes = stride * (UINT)h;
    // 关键：WritePixels 期望**可写**缓冲；给它一份拷贝，避免对 const 源做强转
    std::vector<unsigned char> buf(bgra.begin(), bgra.end());
    if (FAILED(frame->WritePixels((UINT)h, stride, bytes, buf.data()))) {
      if (err) *err = L"WritePixels 失败";
      break;
    }
    if (FAILED(frame->Commit())) { if (err) *err = L"Frame::Commit 失败"; break; }
    if (FAILED(enc->Commit())) { if (err) *err = L"Encoder::Commit 失败"; break; }
    ok = true;
  } while (false);

  if (props) props->Release();
  if (frame) frame->Release();
  if (enc) enc->Release();
  if (stream) stream->Release();
  fac->Release();
  return ok;
}

}  // namespace

std::wstring NormalizePath(std::wstring_view in) {
  std::wstring s(in);
  // 去掉两侧引号（argv 里可能带）
  while (!s.empty() && (s.front() == L'"' || s.front() == L'\'')) s.erase(s.begin());
  while (!s.empty() && (s.back() == L'"' || s.back() == L'\'')) s.pop_back();
  if (s.empty()) return s;
  wchar_t full[MAX_PATH]{};
  DWORD n = GetFullPathNameW(s.c_str(), MAX_PATH, full, nullptr);
  if (n > 0 && n < MAX_PATH) {
    std::wstring dir = full;
    size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
      std::wstring parent = dir.substr(0, slash);
      SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);
    }
    return full;
  }
  return s;
}

bool CaptureRegionToBgra(const RECT& region, std::vector<unsigned char>* bgra, int* w, int* h) {
  if (region.right <= region.left || region.bottom <= region.top) return false;
  DxgiCapture cap;
  if (!cap.Init()) return false;
  for (int i = 0; i < 10; ++i) {
    if (cap.CaptureBgra(region, bgra, w, h)) return true;
    Sleep(60);
  }
  return false;
}

bool WriteBgraToPng(const std::vector<unsigned char>& bgra, int w, int h,
                    const std::wstring& outPath, std::wstring* err) {
  if (w <= 0 || h <= 0 || bgra.size() < (size_t)w * h * 4) {
    if (err) *err = L"帧数据与尺寸不符";
    return false;
  }
  return EncodePng(bgra, w, h, outPath, err);
}

bool CaptureRegionToPng(HWND ctxWindow, const RECT& region, const std::wstring& outPath,
                        std::wstring* err) {
  if (region.right <= region.left || region.bottom <= region.top) {
    if (err) *err = L"区域为空";
    return false;
  }

  DxgiCapture cap;
  if (!cap.Init()) {
    if (err) *err = L"桌面复制初始化失败（无法截屏）";
    return false;
  }

  // 桌面复制只送"有变化"的帧 —— 用窗口位移驱动一帧（与探针同一套做法，不注入输入）。
  std::vector<unsigned char> bgra;
  int w = 0, h = 0;
  bool got = false;
  for (int i = 0; i < 12 && !got; ++i) {
    if (ctxWindow) DxgiCapture::NudgeWindow(ctxWindow);
    got = cap.CaptureBgra(region, &bgra, &w, &h);
  }
  if (!got) {
    if (err) *err = L"多次尝试后仍未取到帧（桌面无变化？）";
    return false;
  }

  if (!EncodePng(bgra, w, h, outPath, err)) return false;

  wchar_t buf[512]{};
  _snwprintf_s(buf, _TRUNCATE, L"截图已写出: %s  (%dx%d)", outPath.c_str(), w, h);
  mf::Log::Info(buf);
  return true;
}

}  // namespace mf
