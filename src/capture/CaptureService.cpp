#include "capture/CaptureService.h"

#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "common/Log.h"
#include "common/Util.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "shell32.lib")

namespace mf {
namespace {

inline bool RectEmpty(const RECT& r) { return r.right <= r.left || r.bottom <= r.top; }

RECT IntersectRect2(const RECT& a, const RECT& b) {
  RECT r{std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right),
         std::min(a.bottom, b.bottom)};
  if (RectEmpty(r)) return RECT{0, 0, 0, 0};
  return r;
}

inline bool RectIntersects(const RECT& a, const RECT& b) {
  return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

inline float HalfToFloat(unsigned short hf) {
  const unsigned sign = (hf >> 15u) & 1u;
  const unsigned exp = (hf >> 10u) & 0x1Fu;
  const unsigned man = hf & 0x3FFu;
  float v;
  if (exp == 0) {
    v = std::ldexp((float)man, -24);
  } else if (exp == 31) {
    // 2026-10-25（P3）：Inf 应映射到最亮（1.0），NaN 应映射到 0；旧实现正好反了，
    //   会让 HDR 高光溢出变成黑斑、NaN 变成白点。
    v = (man == 0) ? 1.0f : 0.0f;
  } else {
    v = std::ldexp((float)(man + 1024), (int)exp - 25);
  }
  return sign ? -v : v;
}

// scRGB（**线性**）→ sRGB 8bit。
//
// ⚠ 2026-10-22 修 KI：原先这里是 `ToByte(v) = v*255`，等于把线性值当 sRGB 用，
//   漏了 linear→sRGB 的传递函数。后果是**暗部整体塌黑**：
//     线性 0.05 左右（人眼看到的中灰，sRGB ≈ 61）会被写成 13；
//     桌面本体越暗，塌得越狠（线性 0.0035 以下直接变 0）。
//   这条缺陷以前不明显，因为面板是"半透明深色 tint 叠在背板上"，黑底只显得面板更黑；
//   2026-10-22 玻璃改成**不透明贴图**后，塌陷被原样搬到屏幕上 ⇒ 暗色壁纸下面板直接变黑。
//
// 口径说明：
//   · HDR 桌面复制的 FP16 帧是 scRGB，1.0 = SDR 参考白（默认 80 nits）⇒ 按 sRGB 编码即可；
//   · >1.0 的高光直接截到 255（不做色调映射：本产品只需要"玻璃背后的颜色"，
//     而玻璃本身还会再压一道白纱，做 HDR 映射反而会让亮部糊成一片白）；
//   · 负值/NaN 归零（scRGB 允许负值，玻璃用不到）。
inline unsigned char LinearToSrgbByte(float v) {
  if (!(v > 0.0f)) return 0;           // 负数与 NaN
  if (v > 1.0f) v = 1.0f;
  const float s = (v <= 0.0031308f) ? (12.92f * v) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
  int iv = (int)(s * 255.0f + 0.5f);
  if (iv < 0) iv = 0;
  if (iv > 255) iv = 255;
  return (unsigned char)iv;
}

double Percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  size_t idx = (size_t)std::min<double>((double)(v.size() - 1), p * (double)(v.size() - 1) + 0.5);
  return v[idx];
}

const wchar_t* LocalFormatName(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: return L"B8G8R8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return L"R8G8B8A8_UNORM";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return L"R16G16B16A16_FLOAT(HDR)";
    default: return L"其他(按 BGRA8 读)";
  }
}

}  // namespace

CaptureRgb CaptureReadPixel(const unsigned char* base, int rowPitch, int x, int y, bool hdr) {
  const unsigned char* p = base + (size_t)y * (size_t)rowPitch;
  if (hdr) {
    // R16G16B16A16_FLOAT 内存序 = R,G,B,A（各 2 字节）。B1 复检实测过 R/B 曾读反的坑。
    const unsigned char* q = p + (size_t)x * 8;
    const unsigned short r = (unsigned short)(q[0] | (q[1] << 8));
    const unsigned short g = (unsigned short)(q[2] | (q[3] << 8));
    const unsigned short b = (unsigned short)(q[4] | (q[5] << 8));
    return CaptureRgb{LinearToSrgbByte(HalfToFloat(r)), LinearToSrgbByte(HalfToFloat(g)),
                      LinearToSrgbByte(HalfToFloat(b))};
  }
  return CaptureRgb{p[x * 4 + 2], p[x * 4 + 1], p[x * 4 + 0]};   // B8G8R8A8
}

std::vector<CaptureSpan> SplitRegionAcrossOutputs(const RECT& regionPx,
                                                  const std::vector<CaptureOutputInfo>& outputs) {
  std::vector<CaptureSpan> spans;
  if (RectEmpty(regionPx)) return spans;
  for (const auto& o : outputs) {
    const RECT clip = IntersectRect2(regionPx, o.boundsPx);
    if (RectEmpty(clip)) continue;
    CaptureSpan s;
    s.outputIndex = o.index;
    s.dstPx = RECT{clip.left - regionPx.left, clip.top - regionPx.top, clip.right - regionPx.left,
                   clip.bottom - regionPx.top};
    s.srcPx = RECT{clip.left - o.boundsPx.left, clip.top - o.boundsPx.top,
                   clip.right - o.boundsPx.left, clip.bottom - o.boundsPx.top};
    spans.push_back(s);
  }
  return spans;
}

struct CaptureService::OutputState {
  int index = 0;
  RECT boundsPx{};
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  IDXGIOutput* output = nullptr;
  IDXGIOutputDuplication* dup = nullptr;
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  ID3D11Texture2D* staging = nullptr;
  int stW = 0, stH = 0;
  DXGI_FORMAT stFmt = DXGI_FORMAT_UNKNOWN;
  bool unavailable = false;
  double retryAtMs = 0;
};

CaptureService::CaptureService() = default;
CaptureService::~CaptureService() { Stop(); }

bool CaptureService::Start(const Options& opt, std::wstring* err) {
  if (running_.load()) return true;
  opt_ = opt;
  if (opt_.maxFps <= 0) opt_.maxFps = 30;
  if (opt_.maxFps > 60) opt_.maxFps = 60;
  quit_.store(false);
  suspended_.store(false);
  running_.store(true);
  worker_ = std::thread([this] { WorkerLoop(); });
  if (err) err->clear();
  return true;
}

void CaptureService::Stop() {
  if (!running_.exchange(false)) return;
  quit_.store(true);
  { std::lock_guard<std::mutex> lk(wakeMu_); wake_.notify_all(); }
  if (worker_.joinable()) worker_.join();
  std::lock_guard<std::mutex> lk(mu_);
  subs_.clear();
}

uint64_t CaptureService::Subscribe(const RECT& regionPx, FrameCallback cb, std::wstring* err) {
  if (!running_.load()) {
    if (err) *err = L"CaptureService 未 Start";
    return 0;
  }
  if (RectEmpty(regionPx)) {
    if (err) *err = L"订阅区域为空";
    return 0;
  }
  std::lock_guard<std::mutex> lk(mu_);
  Subscription s;
  s.id = nextToken_++;
  s.regionPx = regionPx;
  s.cb = std::move(cb);
  subs_.push_back(std::move(s));
  const uint64_t id = subs_.back().id;
  if (subs_.size() == 1) needPump_.store(true);
  { std::lock_guard<std::mutex> wl(wakeMu_); wake_.notify_all(); }
  if (err) err->clear();
  return id;
}

void CaptureService::Unsubscribe(uint64_t token) {
  {
    std::lock_guard<std::mutex> lk(mu_);
    subs_.erase(std::remove_if(subs_.begin(), subs_.end(),
                               [token](const Subscription& s) { return s.id == token; }),
                subs_.end());
  }
  // 2026-10-28（P1-5）：等**在途**的回调返回。只在"此刻已经有一批回调被拷贝出去"时才等，
  //   正常路径（没有帧在交付）计数为 0，直接返回，不引入额外延迟。
  {
    std::unique_lock<std::mutex> lk(mu_);
    cbCv_.wait(lk, [this] { return cbInFlight_ == 0; });
  }
  { std::lock_guard<std::mutex> wl(wakeMu_); wake_.notify_all(); }
}

void CaptureService::UpdateRegion(uint64_t token, const RECT& regionPx) {
  std::lock_guard<std::mutex> lk(mu_);
  for (auto& s : subs_) {
    if (s.id == token) {
      s.regionPx = regionPx;
      break;
    }
  }
}

void CaptureService::Suspend() {
  if (suspended_.exchange(true)) return;
  {
    std::lock_guard<std::mutex> lk(statsMu_);
    ++stats_.suspendTransitions;
  }
  { std::lock_guard<std::mutex> wl(wakeMu_); wake_.notify_all(); }
}

void CaptureService::Resume() {
  if (!suspended_.exchange(false)) return;
  { std::lock_guard<std::mutex> wl(wakeMu_); wake_.notify_all(); }
}

CaptureService::Stats CaptureService::stats() const {
  Stats s;
  {
    std::lock_guard<std::mutex> lk(statsMu_);
    s = stats_;
  }
  s.outputs = outputCount_;
  s.suspended = suspended_.load();
  s.running = running_.load();
  return s;
}

uint64_t CaptureService::ForceAccessLostForTest() {
  wantRebuild_.store(true);
  { std::lock_guard<std::mutex> wl(wakeMu_); wake_.notify_all(); }
  std::lock_guard<std::mutex> lk(statsMu_);
  return stats_.accessLostRebuilds;
}

bool CaptureService::EnsureOutputs(std::wstring* err) {
  if (outputCount_ > 0) return true;
  IDXGIFactory1* factory = nullptr;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) || !factory) {
    if (err) *err = L"CreateDXGIFactory1 失败";
    return false;
  }
  std::vector<std::unique_ptr<OutputState>> list;
  for (UINT a = 0; a < 8 && list.size() < 16; ++a) {
    IDXGIAdapter1* adapter = nullptr;
    if (factory->EnumAdapters1(a, &adapter) == DXGI_ERROR_NOT_FOUND) break;
    for (UINT o = 0; o < 8; ++o) {
      IDXGIOutput* output = nullptr;
      if (adapter->EnumOutputs(o, &output) == DXGI_ERROR_NOT_FOUND) break;
      DXGI_OUTPUT_DESC od{};
      output->GetDesc(&od);
      if (!od.AttachedToDesktop) {
        output->Release();
        continue;
      }
      auto os = std::make_unique<OutputState>();
      os->index = (int)list.size();
      os->boundsPx = od.DesktopCoordinates;
      os->output = output;
      D3D_FEATURE_LEVEL lvl{};
      if (FAILED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                   &os->dev, &lvl, &os->ctx))) {
        mf::Log::Warn(L"CaptureService: 该 output 的 D3D11 设备创建失败，跳过");
        output->Release();
        continue;
      }
      IDXGIOutput1* o1 = nullptr;
      if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&o1)) && o1) {
        IDXGIOutputDuplication* dup = nullptr;
        const HRESULT hr = o1->DuplicateOutput(os->dev, &dup);
        o1->Release();
        if (SUCCEEDED(hr) && dup) {
          os->dup = dup;
          DXGI_OUTDUPL_DESC dd{};
          dup->GetDesc(&dd);
          os->format = dd.ModeDesc.Format;
          mf::Log::Info(std::wstring(L"CaptureService: output[") + std::to_wstring(os->index) +
                        L"] " + od.DeviceName + L" " +
                        std::to_wstring(os->boundsPx.right - os->boundsPx.left) + L"x" +
                        std::to_wstring(os->boundsPx.bottom - os->boundsPx.top) + L" fmt=" +
                        LocalFormatName(dd.ModeDesc.Format));
          list.push_back(std::move(os));
          continue;
        }
        mf::Log::Warn(L"CaptureService: DuplicateOutput 失败（可能被其它抓帧程序占用）");
      }
      if (os->ctx) os->ctx->Release();
      if (os->dev) os->dev->Release();
      output->Release();
    }
    if (adapter) adapter->Release();
  }
  factory->Release();
  if (list.empty()) {
    if (err) *err = L"没有可复制的 output";
    return false;
  }
  outputCount_ = (int)list.size();
  outputs_ = std::make_unique<OutputState[]>(outputCount_);
  for (int i = 0; i < outputCount_; ++i) outputs_[i] = std::move(*list[i]);
  return true;
}

void CaptureService::ReleaseOutputs() {
  for (int i = 0; i < outputCount_; ++i) {
    OutputState& os = outputs_[i];
    if (os.staging) { os.staging->Release(); os.staging = nullptr; }
    if (os.dup) { os.dup->Release(); os.dup = nullptr; }
    if (os.output) { os.output->Release(); os.output = nullptr; }
    if (os.ctx) { os.ctx->Release(); os.ctx = nullptr; }
    if (os.dev) { os.dev->Release(); os.dev = nullptr; }
  }
  outputs_.reset();
  outputCount_ = 0;
}

bool CaptureService::RebuildOutput(size_t index) {
  if (index >= (size_t)outputCount_) return false;
  OutputState& os = outputs_[index];
  if (os.staging) { os.staging->Release(); os.staging = nullptr; os.stW = os.stH = 0; }
  if (os.dup) { os.dup->Release(); os.dup = nullptr; }
  IDXGIOutput1* o1 = nullptr;
  if (!os.output || FAILED(os.output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&o1)) || !o1) {
    os.unavailable = true;
    os.retryAtMs = NowMs() + 1000.0;   // 2026-10-25：失败也要退避，否则工作线程会忙等
    return false;
  }
  IDXGIOutputDuplication* dup = nullptr;
  const HRESULT hr = o1->DuplicateOutput(os.dev, &dup);
  o1->Release();
  if (FAILED(hr) || !dup) {
    os.unavailable = true;
    os.retryAtMs = NowMs() + 1000.0;
    mf::Log::Warn(L"CaptureService: 重建 duplication 失败，1s 后重试");
    return false;
  }
  os.dup = dup;
  os.unavailable = false;
  DXGI_OUTDUPL_DESC dd{};
  dup->GetDesc(&dd);
  os.format = dd.ModeDesc.Format;
  {
    std::lock_guard<std::mutex> lk(statsMu_);
    ++stats_.accessLostRebuilds;
  }
  mf::Log::Info(L"CaptureService: duplication 已重建");
  return true;
}

RECT CaptureService::UnionRegion() const {
  RECT u{0, 0, 0, 0};
  bool first = true;
  {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& s : subs_) {
      if (first) {
        u = s.regionPx;
        first = false;
      } else {
        u.left = std::min(u.left, s.regionPx.left);
        u.top = std::min(u.top, s.regionPx.top);
        u.right = std::max(u.right, s.regionPx.right);
        u.bottom = std::max(u.bottom, s.regionPx.bottom);
      }
    }
  }
  if (first) return RECT{0, 0, 0, 0};
  // ⚠ 不能在这里就裁到"桌面并集"：首次订阅时 output 还没建（outputCount_==0），
  //   裁出来是空集 ⇒ 工作线程永远走不到 EnsureOutputs（实测踩到：全部门禁零帧）。
  //   裁剪放到建完 output 之后（WorkerLoop 里用 bounds 求交）。
  if (outputCount_ <= 0) return u;
  RECT desk{INT_MAX, INT_MAX, INT_MIN, INT_MIN};
  for (int i = 0; i < outputCount_; ++i) {
    desk.left = std::min(desk.left, outputs_[i].boundsPx.left);
    desk.top = std::min(desk.top, outputs_[i].boundsPx.top);
    desk.right = std::max(desk.right, outputs_[i].boundsPx.right);
    desk.bottom = std::max(desk.bottom, outputs_[i].boundsPx.bottom);
  }
  if (desk.left >= desk.right) return RECT{0, 0, 0, 0};
  return IntersectRect2(u, desk);
}

ID3D11Texture2D* CaptureService::GetStaging(OutputState& os, int w, int h, DXGI_FORMAT fmt) {
  if (os.staging && os.stW == w && os.stH == h && os.stFmt == fmt) return os.staging;
  if (os.staging) { os.staging->Release(); os.staging = nullptr; }
  D3D11_TEXTURE2D_DESC td{};
  td.Width = (UINT)w;
  td.Height = (UINT)h;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = fmt;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_STAGING;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (FAILED(os.dev->CreateTexture2D(&td, nullptr, &os.staging))) {
    os.staging = nullptr;
    return nullptr;
  }
  os.stW = w;
  os.stH = h;
  os.stFmt = fmt;
  return os.staging;
}

bool CaptureService::CopyOneOutput(OutputState& os, const RECT& unionPx,
                                   const std::vector<CaptureSpan>& spans,
                                   std::vector<unsigned char>* composite, CaptureFrame* frame,
                                   UINT timeoutMs) {
  if (spans.empty() || !composite) return false;
  const int uw = unionPx.right - unionPx.left;
  const int uh = unionPx.bottom - unionPx.top;
  const size_t need = (size_t)uw * (size_t)uh * 4;
  if (composite->size() != need) composite->assign(need, 0);

  DXGI_OUTDUPL_FRAME_INFO fi{};
  IDXGIResource* res = nullptr;
  const double t0 = NowMs();
  HRESULT hr = os.dup->AcquireNextFrame(timeoutMs, &fi, &res);
  const double t1 = NowMs();
  if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
    std::lock_guard<std::mutex> lk(statsMu_);
    ++stats_.timeouts;
    return false;
  }
  if (hr == DXGI_ERROR_ACCESS_LOST) {
    os.unavailable = true;
    if (os.dup) { os.dup->Release(); os.dup = nullptr; }
    return false;
  }
  if (FAILED(hr)) {
    os.unavailable = true;
    return false;
  }
  {
    std::lock_guard<std::mutex> lk(statsMu_);
    ++stats_.framesAcquired;
  }
  if (fi.AccumulatedFrames == 0 && fi.LastPresentTime.QuadPart == 0) {
    if (res) res->Release();
    os.dup->ReleaseFrame();
    return false;
  }

  // 脏区域过滤：有元数据且与订阅并集无交集 → 跳过拷贝（隐私 + 省工）。
  //   移动矩形（window moved）会让"源位置"也变脏，但 API 只给源点不给源矩形
  //   ⇒ 只要有移动矩形就按"整帧有变化"处理，宁可多拷一次。
  bool intersects = true;
  std::vector<RECT> dirty;
  if (fi.TotalMetadataBufferSize > 0) {
    intersects = false;
    bool hasMove = false;
    // ⚠ 实测（2026-10-21 本机 AMD 780M / Win11 26340）：用 `(0, nullptr)` 查所需大小会得到
    //   **E_INVALIDARG (0x80070057)**，与文档"返回 MORE_DATA 并给出 RequiredSize"不符。
    //   可靠做法：按 `fi.TotalMetadataBufferSize` 一次性分配，再把同一块缓冲分别喂给两个 API
    //   （各自返回实际写入字节数）。这条已写进 known-issues §62。
    std::vector<unsigned char> metaBuf(fi.TotalMetadataBufferSize);
    UINT gotDirty = 0;
    const HRESULT hrDirty =
        metaBuf.empty() ? E_INVALIDARG
                        : os.dup->GetFrameDirtyRects((UINT)metaBuf.size(), (RECT*)metaBuf.data(),
                                                     &gotDirty);
    if (SUCCEEDED(hrDirty) && gotDirty > 0) {
      const RECT* rr = (const RECT*)metaBuf.data();
      for (size_t i = 0; i < gotDirty / sizeof(RECT); ++i) dirty.push_back(rr[i]);
    }
    UINT moveBytes = 0;
    UINT gotMove = 0;
    const HRESULT hrMove =
        metaBuf.empty()
            ? E_INVALIDARG
            : os.dup->GetFrameMoveRects((UINT)metaBuf.size(),
                                        (DXGI_OUTDUPL_MOVE_RECT*)metaBuf.data(), &gotMove);
    if (SUCCEEDED(hrMove)) moveBytes = gotMove;
    hasMove = moveBytes > 0;
    if (hasMove) {
      intersects = true;
    } else {
      for (const RECT& r : dirty) {
        if (RectIntersects(r, unionPx)) { intersects = true; break; }
      }
    }
  }
  if (!intersects) {
    if (res) res->Release();
    os.dup->ReleaseFrame();
    std::lock_guard<std::mutex> lk(statsMu_);
    ++stats_.framesSkippedNoIntersect;
    return false;
  }

  ID3D11Texture2D* src = nullptr;
  if (!res || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src)) || !src) {
    if (res) res->Release();
    os.dup->ReleaseFrame();
    return false;
  }
  D3D11_TEXTURE2D_DESC sd{};
  src->GetDesc(&sd);

  bool any = false;
  double copyMs = 0, mapMs = 0;
  for (const auto& span : spans) {
    if (span.outputIndex != os.index) continue;
    const int w = span.srcPx.right - span.srcPx.left;
    const int h = span.srcPx.bottom - span.srcPx.top;
    if (w <= 0 || h <= 0) continue;
    ID3D11Texture2D* stg = GetStaging(os, w, h, sd.Format);
    if (!stg) continue;
    D3D11_BOX box{};
    box.left = (UINT)span.srcPx.left;
    box.top = (UINT)span.srcPx.top;
    box.front = 0;
    box.right = (UINT)span.srcPx.right;
    box.bottom = (UINT)span.srcPx.bottom;
    box.back = 1;
    const double c0 = NowMs();
    os.ctx->CopySubresourceRegion(stg, 0, 0, 0, 0, src, 0, &box);
    const double c1 = NowMs();
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(os.ctx->Map(stg, 0, D3D11_MAP_READ, 0, &map))) continue;
    const bool hdr = (sd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
    for (int y = 0; y < h; ++y) {
      unsigned char* dst = composite->data() +
                           ((size_t)(span.dstPx.top + y) * (size_t)uw + (size_t)span.dstPx.left) * 4;
      for (int x = 0; x < w; ++x) {
        // ⚠ 必须传整块 base + 绝对 y：CaptureReadPixel 内部会自己加 y*rowPitch。
        //   本行原先传了"已经推进到第 y 行"的指针、又传 y ⇒ 行偏移叠加两次 ⇒ 越界 AV（实测踩到）。
        const CaptureRgb c = CaptureReadPixel((const unsigned char*)map.pData, (int)map.RowPitch, x, y, hdr);
        dst[x * 4 + 0] = c.b;
        dst[x * 4 + 1] = c.g;
        dst[x * 4 + 2] = c.r;
        dst[x * 4 + 3] = 255;
      }
    }
    os.ctx->Unmap(stg, 0);
    const double m1 = NowMs();
    copyMs += c1 - c0;
    mapMs += m1 - c1;
    any = true;
  }

  src->Release();
  res->Release();
  os.dup->ReleaseFrame();

  if (any && frame) {
    frame->regionPx = unionPx;
    frame->w = uw;
    frame->h = uh;
    frame->format = sd.Format;
    frame->acquireMs = t1 - t0;
    frame->copyMs = copyMs;
    frame->mapMs = mapMs;
  }
  return any;
}

void CaptureService::PumpDesktopOnce(const RECT& avoid) {
  RECT desk{INT_MAX, INT_MAX, INT_MIN, INT_MIN};
  for (int i = 0; i < outputCount_; ++i) {
    desk.left = std::min(desk.left, outputs_[i].boundsPx.left);
    desk.top = std::min(desk.top, outputs_[i].boundsPx.top);
    desk.right = std::max(desk.right, outputs_[i].boundsPx.right);
    desk.bottom = std::max(desk.bottom, outputs_[i].boundsPx.bottom);
  }
  if (desk.left >= desk.right) return;
  // 四个角里选离订阅区最远的（避免 4×4 泵窗落进背板）
  const POINT corners[4] = {{desk.left + 2, desk.top + 2},
                            {desk.right - 6, desk.top + 2},
                            {desk.left + 2, desk.bottom - 6},
                            {desk.right - 6, desk.bottom - 6}};
  const POINT ac{(avoid.left + avoid.right) / 2, (avoid.top + avoid.bottom) / 2};
  POINT best = corners[0];
  long long bestD = -1;
  for (const POINT& c : corners) {
    const long long dx = c.x - ac.x, dy = c.y - ac.y;
    const long long d = dx * dx + dy * dy;
    if (d > bestD) {
      bestD = d;
      best = c;
    }
  }
  static std::atomic<bool> clsReady{false};
  const wchar_t* cls = L"MacFolder.CapturePump";
  if (!clsReady.exchange(true)) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);
  }
  HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls, L"",
                           WS_POPUP, best.x, best.y, 4, 4, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  if (!h) return;
  HDC screen = GetDC(nullptr);
  HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = 4;
  bi.bmiHeader.biHeight = -4;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (bmp && bits) {
    unsigned char* p = (unsigned char*)bits;
    for (int i = 0; i < 16; ++i) {
      p[i * 4 + 0] = 255;
      p[i * 4 + 1] = 255;
      p[i * 4 + 2] = 255;
      p[i * 4 + 3] = 255;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    POINT pt{best.x, best.y};
    SIZE sz{4, 4};
    POINT src{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(h, screen, &pt, &sz, mem, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
  }
  if (bmp) DeleteObject(bmp);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  ShowWindow(h, SW_SHOWNOACTIVATE);
  UpdateWindow(h);
  Sleep(30);   // 让合成器把它送进一帧（尽量缩短可见闪窗）
  DestroyWindow(h);
  mf::Log::Info(L"CaptureService: 帧泵已制造一次桌面变化（订阅后首帧）");
}
bool CaptureService::ShouldAutoSuspend() const {
  QUERY_USER_NOTIFICATION_STATE st{};
  if (SUCCEEDED(SHQueryUserNotificationState(&st))) {
    if (st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE || st == QUNS_BUSY)
      return true;
  }
  HWND fg = GetForegroundWindow();
  if (fg) {
    wchar_t cls[64]{};
    if (GetClassNameW(fg, cls, 64) > 0 &&
        (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0))
      return true;
  }
  return false;
}

void CaptureService::WorkerLoop() {
  const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(comHr) && comHr != RPC_E_CHANGED_MODE) {
    mf::Log::Warn(L"CaptureService: CoInitializeEx 失败 hr=" + HrText(comHr) + L"（继续）");
  }
  std::vector<unsigned char> composite;
  double lastEmitMs = 0;
  double lastAutoCheckMs = 0;
  RECT lastUnion{};

  while (!quit_.load()) {
    if (suspended_.load()) {
      bool had = false;
      for (int i = 0; i < outputCount_; ++i) {
        if (outputs_[i].dup) had = true;
      }
      if (had) {
        for (int i = 0; i < outputCount_; ++i) {
          if (outputs_[i].dup) { outputs_[i].dup->Release(); outputs_[i].dup = nullptr; }
        }
        mf::Log::Info(L"CaptureService: 已暂停，duplication 释放");
      }
      std::unique_lock<std::mutex> lk(wakeMu_);
      wake_.wait_for(lk, std::chrono::milliseconds(200));
      continue;
    }

    if (opt_.autoSuspend) {
      const double now = NowMs();
      if (now - lastAutoCheckMs > 500.0) {
        lastAutoCheckMs = now;
        const bool want = ShouldAutoSuspend();
        if (want != autoSuspendNow_.load()) {
          autoSuspendNow_.store(want);
          if (want) {
            suspendedByAuto_ = true;
            Suspend();
          } else if (suspendedByAuto_) {
            suspendedByAuto_ = false;
            Resume();
          }
          continue;
        }
      }
    }

    if (wantRebuild_.exchange(false)) {
      for (int i = 0; i < outputCount_; ++i) {
        if (outputs_[i].dup) { outputs_[i].dup->Release(); outputs_[i].dup = nullptr; }
      }
      mf::Log::Info(L"CaptureService: 测试钩子强制丢弃 duplication");
    }

    const RECT unionPx = UnionRegion();
    if (RectEmpty(unionPx)) {
      if (outputCount_ > 0) ReleaseOutputs();
      std::unique_lock<std::mutex> lk(wakeMu_);
      wake_.wait_for(lk, std::chrono::milliseconds(100));
      continue;
    }

    std::wstring err;
    if (outputCount_ == 0 && !EnsureOutputs(&err)) {
      std::unique_lock<std::mutex> lk(wakeMu_);
      wake_.wait_for(lk, std::chrono::milliseconds(500));
      continue;
    }

    // 建完 output 后再把订阅并集裁到桌面（UnionRegion 在 output 未建时返回原始并集）
    RECT desk{INT_MAX, INT_MAX, INT_MIN, INT_MIN};
    for (int i = 0; i < outputCount_; ++i) {
      desk.left = std::min(desk.left, outputs_[i].boundsPx.left);
      desk.top = std::min(desk.top, outputs_[i].boundsPx.top);
      desk.right = std::max(desk.right, outputs_[i].boundsPx.right);
      desk.bottom = std::max(desk.bottom, outputs_[i].boundsPx.bottom);
    }
    const RECT clipped = IntersectRect2(unionPx, desk);
    if (RectEmpty(clipped)) {
      std::unique_lock<std::mutex> lk(wakeMu_);
      wake_.wait_for(lk, std::chrono::milliseconds(50));
      continue;
    }

    if (clipped.left != lastUnion.left || clipped.top != lastUnion.top ||
        clipped.right != lastUnion.right || clipped.bottom != lastUnion.bottom) {
      lastUnion = clipped;
      composite.clear();
    }

    std::vector<CaptureOutputInfo> infos;
    for (int i = 0; i < outputCount_; ++i) {
      infos.push_back(CaptureOutputInfo{outputs_[i].index, outputs_[i].boundsPx, outputs_[i].format});
    }
    if (needPump_.exchange(false)) PumpDesktopOnce(clipped);
    const std::vector<CaptureSpan> spans = SplitRegionAcrossOutputs(clipped, infos);

    CaptureFrame frame;
    bool gotAny = false;
    const UINT timeoutMs = (outputCount_ == 1) ? (UINT)std::max(1, 1000 / opt_.maxFps) : 1u;
    for (int i = 0; i < outputCount_; ++i) {
      OutputState& os = outputs_[i];
      if (!os.dup) {
        if (NowMs() >= os.retryAtMs) RebuildOutput((size_t)i);
        continue;
      }
      CaptureFrame part;
      if (CopyOneOutput(os, clipped, spans, &composite, &part, timeoutMs)) {
        gotAny = true;
        frame = part;
      }
    }

    if (gotAny) {
      const double minGap = 1000.0 / (double)opt_.maxFps;
      const double now = NowMs();
      if (now - lastEmitMs < minGap) Sleep((DWORD)(minGap - (now - lastEmitMs)));
      lastEmitMs = NowMs();
      frame.bgra = composite.data();
      frame.stride = (clipped.right - clipped.left) * 4;
      uint64_t seq = 0;
      {
        std::lock_guard<std::mutex> lk(statsMu_);
        seq = ++stats_.framesDelivered;
        stats_.avgAcquireMs = (stats_.avgAcquireMs * (double)(seq - 1) + frame.acquireMs) / (double)seq;
        stats_.avgCopyMs = (stats_.avgCopyMs * (double)(seq - 1) + frame.copyMs) / (double)seq;
        stats_.avgMapMs = (stats_.avgMapMs * (double)(seq - 1) + frame.mapMs) / (double)seq;
        const double total = frame.acquireMs + frame.copyMs + frame.mapMs;
        if (total > stats_.maxFrameMs) stats_.maxFrameMs = total;
      }
      frame.seq = seq;
      EmitFrame(frame);
    } else {
      // 2026-10-25（P2）：所有 output 都没有可用帧（无 duplication / 1ms 多屏超时 /
      //   ACCESS_LOST 重试窗口）时，原实现会立刻进入下一轮 busy loop。这里统一退避
      //   20ms，避免“另一个抓帧程序占用/安全桌面”时抓帧线程 100% CPU。
      std::unique_lock<std::mutex> lk(wakeMu_);
      wake_.wait_for(lk, std::chrono::milliseconds(20));
    }
  }
  ReleaseOutputs();
  if (SUCCEEDED(comHr)) CoUninitialize();
}

void CaptureService::EmitFrame(const CaptureFrame& f) {
  std::vector<FrameCallback> cbs;
  {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& s : subs_) {
      if (RectIntersects(s.regionPx, f.regionPx) && s.cb) cbs.push_back(s.cb);
    }
    // 2026-10-28（P1-5）：计数必须在**同一个临界区**里 +1（与拷贝回调表原子地一起做）。
    //   否则存在这个窗口：回调已拷进 cbs、计数还没 +1 ⇒ 此时 Unsubscribe 看到 0 就返回，
    //   宿主随即析构，而抓帧线程马上开始调那个已经悬空的 cb。
    if (!cbs.empty()) ++cbInFlight_;
  }
  for (auto& cb : cbs) cb(f);   // ⚠ 在抓帧线程上调；UI 侧请自行 PostMessage
  if (!cbs.empty()) {
    {
      std::lock_guard<std::mutex> lk(mu_);
      --cbInFlight_;
    }
    cbCv_.notify_all();
  }
}

bool CaptureService::BenchRegion(const RECT& regionPx, int iterations,
                                 const std::function<void()>& makeChange, BenchResult* out,
                                 std::wstring* err) {
  if (!out) return false;
  if (iterations < 5) iterations = 5;
  if (RectEmpty(regionPx)) {
    if (err) *err = L"区域为空";
    return false;
  }

  // 自带一套设备/duplication：不复用工作线程的 OutputState —— 否则 staging 与 dup 会被两边并发使用。
  IDXGIFactory1* factory = nullptr;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) || !factory) {
    if (err) *err = L"CreateDXGIFactory1 失败";
    return false;
  }
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  IDXGIOutputDuplication* dup = nullptr;
  RECT outBounds{};
  const POINT center{(regionPx.left + regionPx.right) / 2, (regionPx.top + regionPx.bottom) / 2};
  bool found = false;
  for (UINT a = 0; a < 8 && !found; ++a) {
    IDXGIAdapter1* adapter = nullptr;
    if (factory->EnumAdapters1(a, &adapter) == DXGI_ERROR_NOT_FOUND) break;
    for (UINT o = 0; o < 8 && !found; ++o) {
      IDXGIOutput* output = nullptr;
      if (adapter->EnumOutputs(o, &output) == DXGI_ERROR_NOT_FOUND) break;
      DXGI_OUTPUT_DESC od{};
      output->GetDesc(&od);
      if (od.AttachedToDesktop && PtInRect(&od.DesktopCoordinates, center)) {
        IDXGIOutput1* o1 = nullptr;
        if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&o1)) && o1) {
          D3D_FEATURE_LEVEL lvl{};
          if (SUCCEEDED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                          D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                          D3D11_SDK_VERSION, &dev, &lvl, &ctx))) {
            if (SUCCEEDED(o1->DuplicateOutput(dev, &dup)) && dup) {
              outBounds = od.DesktopCoordinates;
              found = true;
            }
          }
          o1->Release();
          // 2026-10-25（P3）：这个 output 失败时释放设备，避免下一次循环 D3D11CreateDevice
          //   覆盖 dev/ctx 造成泄漏。
          if (!found) {
            if (dup) { dup->Release(); dup = nullptr; }
            if (ctx) { ctx->Release(); ctx = nullptr; }
            if (dev) { dev->Release(); dev = nullptr; }
          }
        }
      }
      output->Release();
    }
    if (adapter) adapter->Release();
  }
  factory->Release();
  if (!found) {
    // 2026-10-25（P3）：失败路径也要释放已经创建的设备/上下文（旧实现直接 return，
    //   多次 bench 会累积）。
    if (dup) dup->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    if (err) *err = L"找不到包含该区域的 output（或 DuplicateOutput 失败）";
    return false;
  }

  DXGI_OUTDUPL_FRAME_INFO fi{};
  IDXGIResource* res = nullptr;
  if (makeChange) makeChange();   // 必须在 duplication 建好之后制造变化
  const double t0 = NowMs();
  HRESULT hr = dup->AcquireNextFrame(2000, &fi, &res);
  const double t1 = NowMs();
  if (FAILED(hr)) {
    if (err) *err = (hr == DXGI_ERROR_WAIT_TIMEOUT)
                        ? L"等待桌面变化超时（请先制造一次桌面变化）"
                        : L"AcquireNextFrame 失败";
    dup->Release();
    ctx->Release();
    dev->Release();
    return false;
  }
  ID3D11Texture2D* src = nullptr;
  if (!res || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src)) || !src) {
    if (res) res->Release();
    dup->ReleaseFrame();
    dup->Release();
    ctx->Release();
    dev->Release();
    if (err) *err = L"取帧资源不是纹理";
    return false;
  }
  D3D11_TEXTURE2D_DESC sd{};
  src->GetDesc(&sd);
  RECT local{regionPx.left - outBounds.left, regionPx.top - outBounds.top,
             regionPx.right - outBounds.left, regionPx.bottom - outBounds.top};
  local = IntersectRect2(local, RECT{0, 0, (LONG)sd.Width, (LONG)sd.Height});
  const int w = local.right - local.left;
  const int h = local.bottom - local.top;
  D3D11_TEXTURE2D_DESC td{};
  td.Width = (UINT)w;
  td.Height = (UINT)h;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = sd.Format;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_STAGING;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* stg = nullptr;
  if (w <= 0 || h <= 0 || RectEmpty(local) || FAILED(dev->CreateTexture2D(&td, nullptr, &stg))) {
    src->Release();
    res->Release();
    dup->ReleaseFrame();
    dup->Release();
    ctx->Release();
    dev->Release();
    if (err) *err = L"区域无效或 staging 创建失败";
    return false;
  }
  D3D11_BOX box{};
  box.left = (UINT)local.left;
  box.top = (UINT)local.top;
  box.right = (UINT)local.right;
  box.bottom = (UINT)local.bottom;
  box.back = 1;
  std::vector<double> copy, map, both;
  for (int i = 0; i < iterations; ++i) {
    const double c0 = NowMs();
    ctx->CopySubresourceRegion(stg, 0, 0, 0, 0, src, 0, &box);
    const double c1 = NowMs();
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m))) break;
    ctx->Unmap(stg, 0);
    const double c2 = NowMs();
    copy.push_back(c1 - c0);
    map.push_back(c2 - c1);
    both.push_back(c2 - c0);
  }
  stg->Release();
  src->Release();
  res->Release();
  dup->ReleaseFrame();
  dup->Release();
  ctx->Release();
  dev->Release();
  if (copy.empty()) {
    if (err) *err = L"拷贝/回读全部失败";
    return false;
  }
  out->iterations = (int)copy.size();
  out->w = w;
  out->h = h;
  out->hdr = (sd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
  out->acquireMs = t1 - t0;
  out->copyP50 = Percentile(copy, 0.50);
  out->copyP95 = Percentile(copy, 0.95);
  out->copyMax = *std::max_element(copy.begin(), copy.end());
  out->mapP50 = Percentile(map, 0.50);
  out->mapP95 = Percentile(map, 0.95);
  out->mapMax = *std::max_element(map.begin(), map.end());
  out->copyMapP50 = Percentile(both, 0.50);
  out->copyMapP95 = Percentile(both, 0.95);
  out->copyMapMax = *std::max_element(both.begin(), both.end());
  if (err) err->clear();
  return true;
}

}  // namespace mf
