// MacFolder · ui/CompositionHost.cpp
// DComp 呈现层实现。**不碰交互、不碰渲染**，只负责"把一张 BGRA 放到窗口上"。

#include "ui/CompositionHost.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>

#include "common/Log.h"

#include <chrono>

#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;

namespace mf {

struct CompositionHost::Impl {
  ComPtr<ID3D11Device> d3d;
  ComPtr<ID3D11DeviceContext> ctx;
  ComPtr<IDCompositionDevice> dcomp;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual> root;
  ComPtr<IDCompositionVisual> contentVisual;
  // G2 实测（2026-10-23）：动画期窗口尺寸逐帧变，固定 surface 每帧 CreateSurface +
  //   SetContent = 每帧重分配（D54 平滑度 3% 上界实测抖到 58%，帧中位 2×vsync）。
  //   ⇒ 虚拟 surface 的 Resize 不换对象；staging 也按尺寸复用。
  //
  // G3 实测（2026-10-23）：单 surface 下 BeginDraw/Commit 与 DWM 的消费**互锁** ——
  //   DWM 合成期间 tile 被占，我们的更新只能等（实测循环锁 ~12ms/帧，关 DwmFlush 也不变）。
  //   ⇒ 经典双缓冲：两块虚拟 surface 交替，A 被合成时画 B，互不相等。
  ComPtr<IDCompositionVirtualSurface> surf[2];
  int cur = 0;
  int surfW = 0;
  int surfH = 0;
  // ---- G4：玻璃层（双缓冲同款；z 序在 contentVisual 之下）----
  ComPtr<IDCompositionVisual> glassVisual;
  ComPtr<IDCompositionVirtualSurface> glassSurf[2];
  int glassCur = 0;
  int glassW = 0, glassH = 0;
  ComPtr<ID3D11Texture2D> staging;
  int stgW = 0;
  int stgH = 0;
  HWND hwnd = nullptr;
  std::wstring err;

  bool EnsureSurface(int w, int h);
};

// surface 固定尺寸一次分配（动画期窗口逐帧变尺寸 ⇒ 每帧 Resize 会把两块 surface 的
//   tile 全部失效重分配 = 每帧停顿，G3 实测抖动 46% 的主要嫌疑）。
//   改为**至少 1024×1024**，每帧只 BeginDraw 当前可见矩形（虚拟 surface 支持增量更新）。
//   超出窗口的部分不可见；窗口长大时新增带必然落在当帧的更新矩形内 ⇒ 无陈旧鬼影。
//   2026-10-25（P2）：300% DPI 的 5×4 面板宽约 1068 > 1024，固定尺寸会让 BeginDraw
//   失败；改为按需扩到内容尺寸（只在第一次遇到更大内容时重建）。
static constexpr UINT kSurfMin = 1024;

bool CompositionHost::Impl::EnsureSurface(int w, int h) {
  const UINT needW = (UINT)std::max<int>(kSurfMin, w);
  const UINT needH = (UINT)std::max<int>(kSurfMin, h);
  if (surf[0] && surfW >= (int)needW && surfH >= (int)needH) return true;
  if (w <= 0 || h <= 0) return false;
  for (int i = 0; i < 2; ++i) {
    surf[i].Reset();   // 扩大尺寸时重建；旧 surface 由 ComPtr 释放
    HRESULT hr = dcomp->CreateVirtualSurface(needW, needH, DXGI_FORMAT_B8G8R8A8_UNORM,
                                             DXGI_ALPHA_MODE_PREMULTIPLIED,
                                             surf[i].GetAddressOf());
    if (FAILED(hr)) {
      err = L"CreateVirtualSurface 失败 hr=" + std::to_wstring((long)hr);
      return false;
    }
  }
  HRESULT hr = contentVisual->SetContent(surf[0].Get());
  if (FAILED(hr)) {
    err = L"SetContent 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  surfW = (int)needW;
  surfH = (int)needH;
  return true;
}

CompositionHost::~CompositionHost() { Shutdown(); }

// ⚠ 不能用 surface 作为就绪判据：surface 是在**第一次 PresentContent** 才创建的，
//   而调用方要先问 ready() 再决定走不走这条路 ⇒ 会永远走不到（实测：帧数恒 0）。
//   就绪 = DComp 设备与目标都建好了。
bool CompositionHost::ready() const { return impl_ && impl_->dcomp && impl_->root; }

const std::wstring& CompositionHost::lastError() const {
  static const std::wstring kEmpty;
  return impl_ ? impl_->err : kEmpty;
}

bool CompositionHost::Init(HWND hwnd, std::wstring* err) {
  if (!hwnd) {
    if (err) *err = L"hwnd 为空";
    return false;
  }
  if (!impl_) impl_ = new Impl();
  Impl* m = impl_;
  m->hwnd = hwnd;

  // 1) D3D11 设备（DComp 要求 BGRA 支持）
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                              D3D_FEATURE_LEVEL_10_1};
  D3D_FEATURE_LEVEL got{};
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, want,
                                 ARRAYSIZE(want), D3D11_SDK_VERSION, m->d3d.GetAddressOf(), &got,
                                 m->ctx.GetAddressOf());
  if (FAILED(hr)) {
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, want, ARRAYSIZE(want),
                           D3D11_SDK_VERSION, m->d3d.GetAddressOf(), &got, m->ctx.GetAddressOf());
  }
  if (FAILED(hr)) {
    m->err = L"D3D11CreateDevice 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }

  // 2) DComp 设备
  ComPtr<IDXGIDevice> dxgi;
  if (FAILED(m->d3d.As(&dxgi))) {
    m->err = L"取 IDXGIDevice 失败";
    if (err) *err = m->err;
    return false;
  }
  hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(m->dcomp.GetAddressOf()));
  if (FAILED(hr)) {
    m->err = L"DCompositionCreateDevice 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  hr = m->dcomp->CreateTargetForHwnd(hwnd, TRUE, m->target.GetAddressOf());
  if (FAILED(hr)) {
    m->err = L"CreateTargetForHwnd 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  hr = m->dcomp->CreateVisual(m->root.GetAddressOf());
  if (FAILED(hr)) {
    m->err = L"CreateVisual(root) 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  hr = m->dcomp->CreateVisual(m->contentVisual.GetAddressOf());
  if (FAILED(hr)) {
    m->err = L"CreateVisual(content) 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  // 内容层暂时直接挂在 root 下；S3 会把玻璃 visual 插到它**下面**（先 AddVisual 的在下）
  hr = m->root->AddVisual(m->contentVisual.Get(), FALSE, nullptr);
  if (FAILED(hr)) {
    m->err = L"AddVisual 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  hr = m->dcomp->CreateVisual(m->glassVisual.GetAddressOf());
  if (SUCCEEDED(hr)) hr = m->root->AddVisual(m->glassVisual.Get(), TRUE, nullptr);
  if (FAILED(hr)) {
    m->err = L"玻璃 AddVisual 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  hr = m->target->SetRoot(m->root.Get());
  if (FAILED(hr)) {
    m->err = L"SetRoot 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  hr = m->dcomp->Commit();
  if (FAILED(hr)) {
    m->err = L"Commit 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  Log::Info(L"CompositionHost: DComp 就绪（featureLevel=" + std::to_wstring((int)got) + L"）");
  return true;
}

void CompositionHost::Shutdown() {
  if (!impl_) return;
  delete impl_;
  impl_ = nullptr;
}

bool CompositionHost::PresentContent(const uint8_t* bgra, int w, int h) {
  if (!impl_ || !bgra || w <= 0 || h <= 0) return false;
  Impl* m = impl_;
  if (!m->EnsureSurface(w, h)) return false;

  // BeginDraw(整块) → 更新底层纹理 → EndDraw
  using clk = std::chrono::steady_clock;
  const auto t0 = clk::now();
  // 双缓冲交替：DWM 合成 A 时我们画 B（SetContent 切到 B，A 等它合成完自然释放）
  m->cur ^= 1;
  IDCompositionVirtualSurface* surface = m->surf[m->cur].Get();
  HRESULT hr = m->contentVisual->SetContent(surface);
  if (FAILED(hr)) {
    m->err = L"SetContent(交替) 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  POINT off{};
  ComPtr<ID3D11Texture2D> dst;
  const RECT update{0, 0, w, h};   // 只更新本帧可见区（虚拟 surface 增量更新）
  hr = surface->BeginDraw(&update, IID_PPV_ARGS(dst.GetAddressOf()), &off);
  const auto t1 = clk::now();
  if (FAILED(hr)) {
    m->err = L"BeginDraw 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  // 2026-10-25（P2）：BeginDraw 成功后任何提前 return 都必须 EndDraw，否则 surface
  //   会一直停在“绘制中”，后续 BeginDraw 可能永久失败。
  auto failDraw = [&](const std::wstring& msg) {
    m->err = msg;
    surface->EndDraw();
    return false;
  };
  // ⚠ BeginDraw 返回的是**整张** surface 纹理，off 是本次更新在其中的偏移。
  //   ⚠⚠ 上传必须走 **staging + CopySubresourceRegion**，不能用 UpdateSubresource 直写：
  //     D64 首次真机切换"窗口不可见"，事后复盘最可疑的就是这里 —— 部分 DWM/驱动组合下
  //     UpdateSubresource 对 DComp surface 纹理**静默不生效**（命令被丢，HRESULT 还是 S_OK）。
  //     staging 拷贝是官方文档给的路径，两条路都写在这里供 parity 对照。
  if (!dst) return failDraw(L"BeginDraw 返回 S_OK 但纹理为空");
  // ⚠⚠ 两个实测坑（G1 探针抓到，2026-10-23）：
  //   ① DComp surface 的底层纹理是**虚拟化 tile**（240×180 的 surface 拿到 1024×960 的纹理，
  //      misc 含 SHARED_NTHANDLE）—— 绝不能按 surface 尺寸 CopyResource 整块；
  //   ② staging 必须按**内容尺寸**建，RowPitch 才等于 w*4；先按 tile 尺寸带 init 数据建
  //      = CreateTexture2D 按它的行距读 3.9MB 源缓冲（只有 172KB）⇒ 越界 AV（实测当场崩）。
  //   ⇒ 正解：staging = 内容尺寸 + Map 逐行拷，再 CopySubresourceRegion 到 (off)。
  // staging 按尺寸复用（动画期尺寸逐帧变时才重建；重建一张小 staging ≈ 微秒级）
  if (!m->staging || m->stgW != w || m->stgH != h) {
    D3D11_TEXTURE2D_DESC stg{};
    stg.Width = (UINT)w;
    stg.Height = (UINT)h;
    stg.MipLevels = 1;
    stg.ArraySize = 1;
    stg.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    stg.SampleDesc.Count = 1;
    // DYNAMIC + Map(DISCARD)：STAGING 的 Map(WRITE) 会等 GPU 消费完上一次拷贝（同步点），
    //   实测它把每帧工作从 4.5ms 顶到 6.7ms、越过 8.3ms 合成边界 ⇒ 节拍翻倍（D54 抖动 57%）。
    //   DISCARD 让驱动直接换一块后备内存，无等待。
    stg.Usage = D3D11_USAGE_DYNAMIC;
    stg.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    // ⚠ DYNAMIC 不能带 MISC_GDI_COMPATIBLE（E_INVALIDARG，--dcomp 首跑实测）；
    //   DYNAMIC 纹理作为 CopySubresourceRegion 源需要 SHADER_RESOURCE bind flag。
    stg.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    stg.MiscFlags = 0;
    HRESULT thr = m->d3d->CreateTexture2D(&stg, nullptr, m->staging.GetAddressOf());
    if (FAILED(thr)) {
      return failDraw(L"建 staging 纹理失败 hr=" + std::to_wstring((long)thr));
    }
    m->stgW = w;
    m->stgH = h;
  }
  {
    D3D11_MAPPED_SUBRESOURCE map{};
    hr = m->ctx->Map(m->staging.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
    if (FAILED(hr)) {
      return failDraw(L"Map staging 失败 hr=" + std::to_wstring((long)hr));
    }
    const size_t rowBytes = (size_t)w * 4;
    const uint8_t* src = bgra;
    uint8_t* dstRow = (uint8_t*)map.pData;
    for (int y = 0; y < h; ++y) {
      memcpy(dstRow, src, rowBytes);
      src += rowBytes;
      dstRow += map.RowPitch;
    }
    m->ctx->Unmap(m->staging.Get(), 0);
  }
  D3D11_BOX box{0, 0, 0, (UINT)w, (UINT)h, 1};
  m->ctx->CopySubresourceRegion(dst.Get(), 0, (UINT)off.x, (UINT)off.y, 0,
                                m->staging.Get(), 0, &box);
  const auto t2 = clk::now();
  hr = surface->EndDraw();
  if (FAILED(hr)) {
    m->err = L"EndDraw 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  hr = m->dcomp->Commit();
  const auto t3 = clk::now();
  if (FAILED(hr)) {
    m->err = L"Commit 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  // G2 临时诊断：哪一段 >2ms 就报哪段（BeginDraw 可能等 DWM 归还 tile）
  const double d01 = std::chrono::duration<double, std::milli>(t1 - t0).count();
  const double d12 = std::chrono::duration<double, std::milli>(t2 - t1).count();
  const double d23 = std::chrono::duration<double, std::milli>(t3 - t2).count();
  if (d01 > 2.0 || d12 > 2.0 || d23 > 2.0) {
    Log::Warn(L"CompositionHost: 慢段 beginDraw=" + std::to_wstring(d01) +
              L"ms map+copy=" + std::to_wstring(d12) + L"ms endDraw+commit=" +
              std::to_wstring(d23) + L"ms size=" + std::to_wstring(w) + L"x" +
              std::to_wstring(h));
  }
  return true;
}

ID3D11Device* CompositionHost::device() {
  return impl_ ? impl_->d3d.Get() : nullptr;
}

ID3D11DeviceContext* CompositionHost::context() {
  return impl_ ? impl_->ctx.Get() : nullptr;
}

bool CompositionHost::PresentGlassFrame(const uint8_t* bgraPremul, int w, int h) {
  if (!impl_ || !bgraPremul || w <= 0 || h <= 0) return false;
  Impl* m = impl_;
  // 玻璃 surface 尺寸 = 玻璃尺寸；状态切换（尺寸变）时重建（低频）。
  if (!m->glassSurf[0] || m->glassW != w || m->glassH != h) {
    for (int i = 0; i < 2; ++i) {
      m->glassSurf[i].Reset();
      HRESULT hr = m->dcomp->CreateVirtualSurface((UINT)w, (UINT)h, DXGI_FORMAT_B8G8R8A8_UNORM,
                                                  DXGI_ALPHA_MODE_PREMULTIPLIED,
                                                  m->glassSurf[i].GetAddressOf());
      if (FAILED(hr)) {
        m->err = L"玻璃 CreateVirtualSurface 失败 hr=" + std::to_wstring((long)hr);
        return false;
      }
    }
    HRESULT hr = m->glassVisual->SetContent(m->glassSurf[0].Get());
    if (FAILED(hr)) {
      m->err = L"玻璃 SetContent 失败 hr=" + std::to_wstring((long)hr);
      return false;
    }
    m->glassW = w;
    m->glassH = h;
    m->glassCur = 0;
  }
  m->glassCur ^= 1;
  IDCompositionVirtualSurface* surface = m->glassSurf[m->glassCur].Get();
  HRESULT hr = m->glassVisual->SetContent(surface);
  if (FAILED(hr)) {
    m->err = L"玻璃 SetContent(交替) 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  const RECT update{0, 0, w, h};
  ComPtr<ID3D11Texture2D> tex;
  POINT off{};
  hr = surface->BeginDraw(&update, IID_PPV_ARGS(tex.GetAddressOf()), &off);
  if (FAILED(hr)) {
    m->err = L"玻璃 BeginDraw 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  auto failGlass = [&](const std::wstring& msg) {
    m->err = msg;
    surface->EndDraw();
    return false;
  };
  if (!tex) return failGlass(L"玻璃 BeginDraw 返回空纹理");
  // 与内容层同一模式（staging + CopySubresourceRegion，G1 验证过安全）：
  //   UpdateSubresource 直写 DComp tile 会静默失效（G1 实测）。
  D3D11_TEXTURE2D_DESC sd{};
  tex->GetDesc(&sd);
  D3D11_TEXTURE2D_DESC stg = sd;
  stg.Width = (UINT)w;
  stg.Height = (UINT)h;
  stg.MipLevels = 1;
  stg.ArraySize = 1;
  stg.SampleDesc.Count = 1;
  stg.Usage = D3D11_USAGE_STAGING;
  stg.BindFlags = 0;
  stg.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  stg.MiscFlags = 0;
  ComPtr<ID3D11Texture2D> staging;
  if (FAILED(m->d3d->CreateTexture2D(&stg, nullptr, staging.GetAddressOf()))) {
    return failGlass(L"玻璃 staging 创建失败");
  }
  {
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(m->ctx->Map(staging.Get(), 0, D3D11_MAP_WRITE, 0, &map))) {
      return failGlass(L"玻璃 Map staging 失败");
    }
    const size_t rowBytes = (size_t)w * 4;
    const uint8_t* src = bgraPremul;
    uint8_t* dstRow = (uint8_t*)map.pData;
    for (int y = 0; y < h; ++y) {
      memcpy(dstRow, src, rowBytes);
      src += rowBytes;
      dstRow += map.RowPitch;
    }
    m->ctx->Unmap(staging.Get(), 0);
  }
  D3D11_BOX box{0, 0, 0, (UINT)w, (UINT)h, 1};
  m->ctx->CopySubresourceRegion(tex.Get(), 0, (UINT)off.x, (UINT)off.y, 0,
                                staging.Get(), 0, &box);
  hr = surface->EndDraw();
  if (FAILED(hr)) {
    m->err = L"玻璃 EndDraw 失败 hr=" + std::to_wstring((long)hr);
    return false;
  }
  return true;
}

void CompositionHost::SetGlassOffset(int x, int y) {
  if (!impl_ || !impl_->glassVisual) return;
  impl_->glassVisual->SetOffsetX((float)x);
  impl_->glassVisual->SetOffsetY((float)y);
}

}  // namespace mf
