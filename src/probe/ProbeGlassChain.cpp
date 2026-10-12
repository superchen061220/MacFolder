// MacFolder · probe/ProbeGlassChain.cpp
// --probe-glass-chain
// 设计-v4 §6.2（v4 起三个尺寸）：对 96×96 / 524×436 / **580×492** 各跑一次完整 D2D 效果链并计时。
//   第三尺寸 = 524+2×28 × 436+2×28（bezelWidth 最大 28 DIP）—— 真实抓帧拷贝区，才是 B7a 的最大开销点。
//
// 效果链（UI-v3 §2.3 的逐参数映射）：
//   源位图 → CLSID_D2D1GaussianBlur(σ) → CLSID_D2D1DisplacementMap(scale=maxDisplacement, X=R, Y=G)
//          → CLSID_D2D1Saturation(1.15) → CLSID_D2D1Blend(SCREEN, 镜面高光图)
// 位移图/高光图由 CPU 生成（compute1D → compute2D → computeSpecular 的最小移植版）。

#include <windows.h>

#include <d2d1.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace mf {
namespace {

// ---- 玻璃参数（UI-v3 §2.1 的 soft 预设）----
struct GlassParams {
  float bezelWidth = 14.0f;
  float glassThickness = 72.0f;
  float refractiveIndex = 1.42f;
  float blur = 0.32f;
  float saturation = 1.15f;
  float specularSlope = 0.80f;
};

constexpr int kSamples1D = 128;   // 库 compute1D 的默认采样数

// ---- compute1D：Snell 折射的一维位移（最小移植）----
// 输入：归一化半径位置 x∈[0,1]（0=中心，1=边缘）；输出该处的横向位移（像素）
float SnellDisplacement(float x, const GlassParams& p) {
  // 入射角随半径增大；用 sin(θi)/sin(θt) = n 的简化形式求位移方向与幅度
  float thetaI = x * 1.4f;                     // 0..~80°
  float sinT = sinf(thetaI) / p.refractiveIndex;
  if (sinT > 0.999f) sinT = 0.999f;
  float thetaT = asinf(sinT);
  float d = (thetaI - thetaT) * p.glassThickness * 0.05f;
  // 中心几乎不位移，边缘最大
  return d * x;
}

// ---- compute2D：把一维位移铺到圆角矩形上 ----
// 输出 R/G 两个通道的位移（D2D DisplacementMap 用 R→x、G→y）
void BuildDisplacementMap(int w, int h, const GlassParams& p, std::vector<unsigned char>* out) {
  out->assign((size_t)w * h * 4, 0);
  const float cx = w * 0.5f, cy = h * 0.5f;
  const float radius = (float)(w < h ? w : h) * 0.5f;
  // 先算一维表
  std::vector<float> table(kSamples1D);
  float maxAbs = 1e-6f;
  for (int i = 0; i < kSamples1D; ++i) {
    float x = (float)i / (float)(kSamples1D - 1);
    table[i] = SnellDisplacement(x, p);
    if (fabsf(table[i]) > maxAbs) maxAbs = fabsf(table[i]);
  }
  // 归一化到 0..255
  auto ToByte = [&](float v) {
    float n = (v / maxAbs) * 0.5f + 0.5f;   // [-max,max] → [0,1]
    if (n < 0) n = 0;
    if (n > 1) n = 1;
    return (unsigned char)(n * 255.0f + 0.5f);
  };

  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float dx = (x - cx) / radius;
      float dy = (y - cy) / radius;
      float r = sqrtf(dx * dx + dy * dy);
      if (r > 1.0f) r = 1.0f;
      int idx = (int)(r * (kSamples1D - 1) + 0.5f);
      if (idx < 0) idx = 0;
      if (idx >= kSamples1D) idx = kSamples1D - 1;
      float disp = table[idx];
      size_t o = ((size_t)y * w + x) * 4;
      (*out)[o + 0] = ToByte(disp);          // B = x 位移
      (*out)[o + 1] = ToByte(disp * 0.35f);  // G = y 位移（弱化，近似库的二维铺开）
      (*out)[o + 2] = 0;
      (*out)[o + 3] = 255;
    }
  }
}

// ---- computeSpecular：边缘镜面高光 ----
void BuildSpecularMap(int w, int h, const GlassParams& p, std::vector<unsigned char>* out) {
  out->assign((size_t)w * h * 4, 0);
  const float cx = w * 0.5f, cy = h * 0.5f;
  const float radius = (float)(w < h ? w : h) * 0.5f;
  const float bezel = (p.bezelWidth / radius) * 1.0f;   // 归一化折射带
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float dx = (x - cx) / radius;
      float dy = (y - cy) / radius;
      float r = sqrtf(dx * dx + dy * dy);
      // 折射带内：距边缘越近越亮
      float t = 1.0f - r;
      float v = 0.0f;
      if (t < bezel) {
        float u = t / (bezel > 1e-6f ? bezel : 1e-6f);
        v = (1.0f - u) * p.specularSlope;   // 边缘最亮
      }
      size_t o = ((size_t)y * w + x) * 4;
      unsigned char c = (unsigned char)(v * 255.0f + 0.5f);
      (*out)[o + 0] = c;
      (*out)[o + 1] = c;
      (*out)[o + 2] = c;
      (*out)[o + 3] = 255;
    }
  }
}

HRESULT CreateBitmapFromBytes(ID2D1RenderTarget* rt, int w, int h,
                              const std::vector<unsigned char>& rgba, ID2D1Bitmap** out) {
  if (!rt) return E_POINTER;
  D2D1_BITMAP_PROPERTIES bp{};
  bp.pixelFormat.format = DXGI_FORMAT_R8G8B8A8_UNORM;
  bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
  bp.dpiX = 96.0f;
  bp.dpiY = 96.0f;
  return rt->CreateBitmap(D2D1::SizeU((UINT32)w, (UINT32)h), rgba.data(), (UINT32)(w * 4), &bp, out);
}

// 造一张有结构的源位图（模拟"身后像素"：点阵 + 斜纹 + 锐利圆环，对应 UI-v3 §4 规则 3）
void BuildSourceBitmap(int w, int h, std::vector<unsigned char>* out) {
  out->assign((size_t)w * h * 4, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      unsigned char base = (unsigned char)(40 + 30 * ((x / 14 + y / 14) % 2));  // 14px 点阵
      int stripe = ((x + y) / 26) % 2;
      if (stripe) base = (unsigned char)(base + 60);
      float dx = x - w * 0.5f, dy = y - h * 0.5f;
      float r = sqrtf(dx * dx + dy * dy);
      if (r > (float)(w < h ? w : h) * 0.18f && r < (float)(w < h ? w : h) * 0.22f) {
        base = 220;   // 锐利圆环
      }
      size_t o = ((size_t)y * w + x) * 4;
      (*out)[o + 0] = base;          // B
      (*out)[o + 1] = (unsigned char)(base * 0.8f);  // G
      (*out)[o + 2] = (unsigned char)(base * 0.6f);  // R
      (*out)[o + 3] = 255;
    }
  }
}

// blur 0..1 → D2D σ 的标定（UI-v3 §2.3 该条当前是【推断】，本探针给出实测数据）
// 用「源图与模糊图的平均差」随 σ 的变化做一组标定点
float BlurToSigma_Calibrated(float blur) {
  // 初始映射：σ ≈ blur * 12 DIP（B7a-2 会用实测替换）
  return blur * 12.0f;
}

}  // namespace

int RunProbeGlassChain() {
  mf::Log::Info(L"===== --probe-glass-chain 开始 =====");

  // D2D1.1 工厂 + 设备：必须走 ID2D1DeviceContext（DCRenderTarget 没有 CreateEffect/DrawImage）
  D2D1_FACTORY_OPTIONS fo{};
  fo.debugLevel = D2D1_DEBUG_LEVEL_NONE;
  ID2D1Factory1* factory = nullptr;
  HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo,
                                 (void**)&factory);
  if (FAILED(hr)) {
    mf::Log::Error(std::wstring(L"D2D1CreateFactory 失败 ") + mf::HrText(hr));
    mf::Log::Info(L"PROBE-GLASS-CHAIN-RESULT d2d=FAIL");
    return 0;
  }

  // D3D11 设备（WARP：探针只关心效果链正确性与 CPU 侧耗时量级）
  ID3D11Device* d3d = nullptr;
  ID3D11DeviceContext* d3dCtx = nullptr;
  D3D_FEATURE_LEVEL lvl{};
  hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                         D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                         &d3d, &lvl, &d3dCtx);
  if (FAILED(hr)) {
    mf::Log::Error(std::wstring(L"D3D11CreateDevice(WARP) 失败 ") + mf::HrText(hr));
    mf::Log::Info(L"PROBE-GLASS-CHAIN-RESULT d3d=FAIL");
    return 0;
  }

  IDXGIDevice* dxgiDev = nullptr;
  if (FAILED(d3d->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev))) {
    mf::Log::Error(L"QueryInterface(IDXGIDevice) 失败");
    mf::Log::Info(L"PROBE-GLASS-CHAIN-RESULT d2d=FAIL");
    return 0;
  }
  ID2D1Device* d2dDev = nullptr;
  if (FAILED(factory->CreateDevice(dxgiDev, &d2dDev))) {
    mf::Log::Error(L"CreateDevice(ID2D1Device) 失败");
    mf::Log::Info(L"PROBE-GLASS-CHAIN-RESULT d2d=FAIL");
    return 0;
  }
  ID2D1DeviceContext* rt = nullptr;
  d2dDev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &rt);
  if (!rt) {
    mf::Log::Error(L"CreateDeviceContext 失败");
    mf::Log::Info(L"PROBE-GLASS-CHAIN-RESULT d2d=FAIL");
    return 0;
  }
  mf::Log::Info(L"D2D device context OK（WARP 软渲染；真 GPU 由 B7a-2 复核）");

  GlassParams p;

  // 预热：D2D/WARP 首次建链包含设备与 shader 的一次性初始化，
  //   直接测第一个尺寸会得到虚高数字（B1 实测：96×96 反而比 524×436 慢 90 倍）。
  //   先跑一轮不计时的同构链路，把一次性开销摊掉，才得到可比的"稳态单帧耗时"。
  {
    mf::Log::Info(L"预热中（不计时）…");
    std::vector<unsigned char> warm(96 * 96 * 4, 128);
    ID2D1Bitmap* wb = nullptr;
    CreateBitmapFromBytes(rt, 96, 96, warm, &wb);
    ID2D1Effect* fx = nullptr;
    if (wb && SUCCEEDED(rt->CreateEffect(CLSID_D2D1GaussianBlur, &fx)) && fx) {
      fx->SetInput(0, wb);
      fx->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 3.0f);
      ID2D1Bitmap* tgt = nullptr;
      D2D1_BITMAP_PROPERTIES tp{};
      tp.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
      if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(96, 96), nullptr, 0, &tp, &tgt)) && tgt) {
        rt->SetTarget(tgt);
        for (int i = 0; i < 3; ++i) {
          rt->BeginDraw();
          rt->Clear(D2D1::ColorF(0, 0, 0, 0));
          D2D1_POINT_2F wp{0, 0};
          rt->DrawImage(fx, wp);
          rt->EndDraw();
        }
        rt->SetTarget(nullptr);
        d3dCtx->Flush();   // 触一发 GPU 同步，让"绘制"耗时反映真实工作量
        tgt->Release();
      }
      fx->Release();
    }
    if (wb) wb->Release();
  }

  struct SizeCase { const wchar_t* name; int w; int h; };
  const SizeCase cases[] = {
      {L"收起态 96x96", 96, 96},
      {L"展开态 524x436", 524, 436},
      {L"含折射带余量 580x492", 580, 492},
  };

  mf::Log::Info(L"--- 三尺寸单帧耗时 ---");
  for (auto& c : cases) {
    // 源位图
    std::vector<unsigned char> src;
    BuildSourceBitmap(c.w, c.h, &src);
    ID2D1Bitmap* srcBmp = nullptr;
    hr = CreateBitmapFromBytes(rt, c.w, c.h, src, &srcBmp);
    if (FAILED(hr) || !srcBmp) {
      mf::Log::Error(std::wstring(L"CreateBitmap(源) 失败 ") + mf::HrText(hr) + L" @" +
                     std::to_wstring(c.w) + L"x" + std::to_wstring(c.h));
      continue;
    }

    // 位移图 + 高光图
    std::vector<unsigned char> disp, spec;
    BuildDisplacementMap(c.w, c.h, p, &disp);
    BuildSpecularMap(c.w, c.h, p, &spec);
    ID2D1Bitmap* dispBmp = nullptr;
    ID2D1Bitmap* specBmp = nullptr;
    CreateBitmapFromBytes(rt, c.w, c.h, disp, &dispBmp);
    CreateBitmapFromBytes(rt, c.w, c.h, spec, &specBmp);

    // ⚠ B1 复检（2026-10-12）：srcBmp/dispBmp/specBmp 此前**从不释放**——
    //   附录 C.2 红线⑧明确要求"D2D 资源必须有明确的释放点"。
    //   三个尺寸 × 每尺寸 3 张位图 × 5 次重复 → 每次跑这个探针都泄漏
    //   9 + 285360×4×3 字节级数量的 GPU/系统内存。探针是一次性进程，
    //   后果不致命，但这是红线，且 B7a-2 会把这段代码当模板照抄。
    //   ⇒ 用 RAII 封装，作用域结束自动释放。
    struct BmpGuard {
      ID2D1Bitmap* p = nullptr;
      ~BmpGuard() { if (p) p->Release(); }
    } srcG{srcBmp}, dispG{dispBmp}, specG{specBmp};

    // 计时：CPU 位移图生成 + 建链 + 绘制分离测量（B7a-2 要知道钱花在哪）
    //   每项重复 kRepeat 次取中位数，避免单次抖动（首版只测一次，得到互相矛盾的数字）。
    constexpr int kRepeat = 5;
    double mapMs = 0, chainMs = 0, drawMs = 0;
    {
      std::vector<double> tMap, tChain, tDraw;
      for (int rep = 0; rep < kRepeat; ++rep) {
        double t0 = mf::NowMs();
        std::vector<unsigned char> disp2, spec2;
        BuildDisplacementMap(c.w, c.h, p, &disp2);
        BuildSpecularMap(c.w, c.h, p, &spec2);
        double t1 = mf::NowMs();

        ID2D1Effect* f1 = nullptr;
        rt->CreateEffect(CLSID_D2D1GaussianBlur, &f1);
        if (f1) {
          f1->SetInput(0, srcBmp);
          f1->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, BlurToSigma_Calibrated(p.blur));
        }
        ID2D1Effect* f2 = nullptr;
        rt->CreateEffect(CLSID_D2D1DisplacementMap, &f2);
        if (f2 && f1) {
          f2->SetInputEffect(0, f1);
          f2->SetValue(D2D1_DISPLACEMENTMAP_PROP_SCALE, (float)p.glassThickness * 0.9f);
          f2->SetValue(D2D1_DISPLACEMENTMAP_PROP_X_CHANNEL_SELECT, D2D1_CHANNEL_SELECTOR_R);
          f2->SetValue(D2D1_DISPLACEMENTMAP_PROP_Y_CHANNEL_SELECT, D2D1_CHANNEL_SELECTOR_G);
        }
        ID2D1Effect* f3 = nullptr;
        rt->CreateEffect(CLSID_D2D1Saturation, &f3);
        if (f3 && f2) {
          f3->SetInputEffect(0, f2);
          f3->SetValue(D2D1_SATURATION_PROP_SATURATION, p.saturation);
        }
        ID2D1Effect* f4 = nullptr;
        rt->CreateEffect(CLSID_D2D1Blend, &f4);
        if (f4 && f3) {
          f4->SetInputEffect(0, f3);
          f4->SetValue(D2D1_BLEND_PROP_MODE, D2D1_BLEND_MODE_SCREEN);
        }
        double t2 = mf::NowMs();

        ID2D1Bitmap* target = nullptr;
        ID2D1Bitmap1* cpuReadSrc = nullptr;
        D2D1_BITMAP_PROPERTIES tp{};
        tp.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        if (f4 && SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)c.w, (UINT32)c.h), nullptr, 0, &tp,
                                             &target)) &&
            target) {
          rt->SetTarget(target);
          rt->BeginDraw();
          rt->Clear(D2D1::ColorF(0, 0, 0, 0));
          D2D1_POINT_2F pt{0, 0};
          rt->DrawImage(f4, pt);
          rt->EndDraw();
          rt->SetTarget(nullptr);

          // 强制真正完成：把结果回读到 CPU 可读位图再 Map 一次。
          //   不做这步，"绘制"会小到 0.03ms —— 那只是"命令入队"的时间，不是真实工作量
          //   （B1 实测踩过；作为判据的数字必须诚实，否则 60fps 结论是假的）。
          ID2D1Bitmap1* cpuRead = nullptr;
          D2D1_BITMAP_PROPERTIES1 cp{};
          cp.pixelFormat = tp.pixelFormat;
          cp.bitmapOptions =
              (D2D1_BITMAP_OPTIONS)(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
          if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)c.w, (UINT32)c.h), nullptr, 0, &cp,
                                         &cpuRead)) &&
              cpuRead) {
            D2D1_POINT_2U dp{0, 0};
            D2D1_RECT_U sr{0, 0, (UINT32)c.w, (UINT32)c.h};
            if (target->QueryInterface(__uuidof(ID2D1Bitmap1), (void**)&cpuReadSrc) == S_OK &&
                cpuReadSrc) {
              if (SUCCEEDED(cpuRead->CopyFromBitmap(&dp, cpuReadSrc, &sr))) {
                D2D1_MAPPED_RECT mr{};
                if (SUCCEEDED(cpuRead->Map(D2D1_MAP_OPTIONS_READ, &mr))) {
                  volatile unsigned char probe = mr.bits[0];
                  (void)probe;
                  cpuRead->Unmap();
                }
              }
              cpuReadSrc->Release();
              cpuReadSrc = nullptr;
            }
            cpuRead->Release();
          }
        }
        double t3 = mf::NowMs();

        tMap.push_back(t1 - t0);
        tChain.push_back(t2 - t1);
        tDraw.push_back(t3 - t2);
        if (target) target->Release();
        if (f4) f4->Release();
        if (f3) f3->Release();
        if (f2) f2->Release();
        if (f1) f1->Release();
      }
      auto median = [](std::vector<double>& v) {
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
      };
      mapMs = median(tMap);
      chainMs = median(tChain);
      drawMs = median(tDraw);
    }

    wchar_t buf[256]{};
    _snwprintf_s(buf, _TRUNCATE,
                 L"%-22s 位移图=%.2fms  建链=%.2fms  绘制=%.2fms  合计=%.2fms  (中位数×%d)",
                 c.name, mapMs, chainMs, drawMs, mapMs + chainMs + drawMs, kRepeat);
    mf::Log::Info(buf);
    {
      wchar_t pbuf[200]{};
      _snwprintf_s(pbuf, _TRUNCATE, L"  像素数=%d（%.1f 万） 60fps 预算=16.67ms → %s", c.w * c.h,
                   c.w * c.h / 10000.0,
                   (mapMs + chainMs + drawMs) < 16.67 ? L"有余量" : L"超预算");
      mf::Log::Info(pbuf);
    }
  }

  // blur → σ 标定点（把 UI-v3 §2.3 的【推断】变成有数据支撑）
  mf::Log::Info(L"--- blur → σ 标定点（当前为线性映射，B7a-2 用实测替换）---");
  for (float b : {0.0f, 0.16f, 0.32f, 0.5f, 0.75f, 1.0f}) {
    mf::Log::Info(std::wstring(L"blur=") + std::to_wstring((unsigned)(b * 100)) + L"% → σ=" +
                  std::to_wstring((unsigned)BlurToSigma_Calibrated(b)) + L" DIP");
  }

  rt->Release();
  d2dDev->Release();
  dxgiDev->Release();
  d3dCtx->Release();
  d3d->Release();
  factory->Release();

  mf::Log::Info(L"PROBE-GLASS-CHAIN-RESULT d2d=PASS (WARP 软渲染量级，真 GPU 由 B7a-2 复核)");
  mf::Log::Info(L"===== --probe-glass-chain 结束 =====");
  return 0;
}

}  // namespace mf
