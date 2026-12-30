// MacFolder · ui/GpuGlass.cpp
// GPU 液态玻璃内核。数学与 CPU 版 GlassShader **同源**，逐条对应（注释里标了步骤号）。

#include "ui/GpuGlass.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>   // ComPtr（d3d11.h 不带这个，漏了会连带报一串莫名其妙的错）

#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/Log.h"
#include "ui/GlassShader.h"   // PlateSpec
#include "ui/Theme.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

namespace mf {
namespace {

// D3DCompile 的报错是窄字符：逐字节扩宽（内容都是 ASCII，不必做代码页转换）
std::wstring BlobText(ID3DBlob* blob) {
  if (!blob) return L"";
  const char* p = (const char*)blob->GetBufferPointer();
  const size_t n = blob->GetBufferSize();
  std::wstring w;
  w.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    const char c = p[i];
    w.push_back(c == '\n' ? L' ' : (wchar_t)(unsigned char)c);
  }
  return w;
}

// 内嵌着色器。注意坐标口径：`gSize` 是玻璃像素尺寸，`p` 是玻璃局部像素坐标，
//   采样点 = 玻璃在屏幕上的位置 + p + 法线×位移，再换算到背板 UV。
const char* kGlassHlsl = R"HLSL(
cbuffer P : register(b0) {
  float2 gSize;            float gRadius;      float gPower;
  float2 gGlassOrigin;     float2 gBackdropOrigin;
  float2 gBackdropSize;    float gBand;        float gPeak;
  float  gFalloff;         float gChroma;      float gRimPx;    float gRimStrength;
  float  gRimFloor;        float gRimAmbient;  float gLightAngle; float gBounceStrength;
  float  gBounceH;         float gGlowStrength;float gGlowW;    float gShadowA;
  float  gShadowH;         float gTintTop;     float gTintBottom; float gSat;
  float  gBright;          float gBaseAlpha;   float2 gPad;
};
Texture2D    gBg      : register(t0);
Texture2D    gBgSharp : register(t1);
SamplerState gSmp     : register(s0);

struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

VSOut VSMain(uint id : SV_VertexID) {
  VSOut o;
  float2 uv = float2((id << 1) & 2, id & 2);
  o.uv = uv;
  o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
  return o;
}

// squircle 有向距离（内部为正）+ **向外**单位法线。
// 口径与 CPU 版 EdgeAt() 逐行对应：核心矩形 + p-范数角部，法线取 p-范数的解析梯度。
void Edge(float2 p, out float dist, out float2 nrm) {
  float w = gSize.x, h = gSize.y;
  float r = min(gRadius, 0.5 * min(w, h));
  float n = max(gPower, 2.0);
  float ex = (p.x < r) ? (r - p.x) : ((p.x > w - r) ? (p.x - (w - r)) : 0.0);
  float ey = (p.y < r) ? (r - p.y) : ((p.y > h - r) ? (p.y - (h - r)) : 0.0);
  float sx = (p.x < r) ? -1.0 : ((p.x > w - r) ? 1.0 : 0.0);
  float sy = (p.y < r) ? -1.0 : ((p.y > h - r) ? 1.0 : 0.0);
  if (ex <= 0.0 && ey <= 0.0) {
    float dl = p.x - r, dr = (w - r) - p.x, dt = p.y - r, db = (h - r) - p.y;
    float m = dl; nrm = float2(-1.0, 0.0);
    if (dr < m) { m = dr; nrm = float2(1.0, 0.0); }
    if (dt < m) { m = dt; nrm = float2(0.0, -1.0); }
    if (db < m) { m = db; nrm = float2(0.0, 1.0); }
    dist = r + m;
    return;
  }
  float len = (ex > 0.0 && ey > 0.0) ? pow(pow(ex, n) + pow(ey, n), 1.0 / n) : (ex + ey);
  dist = r - len;
  float gx = (ex > 0.0) ? pow(ex, n - 1.0) : 0.0;
  float gy = (ey > 0.0) ? pow(ey, n - 1.0) : 0.0;
  gx *= sx; gy *= sy;
  float gl = sqrt(gx * gx + gy * gy);
  nrm = (gl > 1e-6) ? float2(gx, gy) / gl : float2(sx, sy);
}

// 背板按屏幕坐标采样（纹理为 R8G8B8A8_UNORM_SRGB 装 BGRA 字节序 ⇒ 硬件先解码为线性光再双线性插值，返回 (B,G,R)）
float3 SampleRaw(float2 screenPt) {
  float2 uv = (screenPt - gBackdropOrigin) / gBackdropSize;
  return gBg.SampleLevel(gSmp, uv, 0).rgb;
}
float3 SampleSharpRaw(float2 screenPt) {
  float2 uv = (screenPt - gBackdropOrigin) / gBackdropSize;
  return gBgSharp.SampleLevel(gSmp, uv, 0).rgb;
}

float3 LinToSrgb3(float3 l) {
  l = saturate(l);
  return (l <= 0.0031308) ? (l * 12.92) : (1.055 * pow(l, 1.0 / 2.4) - 0.055);
}
float LinToSrgb1(float l) {
  l = saturate(l);
  return (l <= 0.0031308) ? (l * 12.92) : (1.055 * pow(l, 1.0 / 2.4) - 0.055);
}

float4 PSMain(VSOut i) : SV_Target {
  float2 p = i.uv * gSize;
  float dist; float2 nrm;
  Edge(p, dist, nrm);
  if (dist < -0.5) discard;
  float cov = saturate(dist + 0.5);

  // ---- 1. 液态弯月面折射（向外采样，线性光空间，与 CPU 同源）----
  float edgeT = saturate(1.0 - dist / max(gBand, 1.0));
  float corner4 = 4.0 * nrm.x * nrm.x * nrm.y * nrm.y;
  float disp = 0.0;
  if (edgeT > 0.0) {
    float baseDisp = (abs(gFalloff - 2.0) < 0.001)
                         ? (edgeT * sqrt(edgeT) * (0.85 + 0.15 * edgeT))
                         : pow(edgeT, max(gFalloff, 0.5) * 0.85);
    float shoulder = 1.15 + 1.65 * corner4;
    float lip = 0.28 * edgeT * edgeT * edgeT * (1.0 + 0.45 * corner4);
    disp = gPeak * (baseDisp * (1.0 + shoulder * (1.0 - edgeT)) + lip);
  }
  float2 sp = gGlassOrigin + p + nrm * disp;
  float3 c;
  float sharpMix = (edgeT > 0.001) ? (gPad.y * edgeT * sqrt(edgeT)) : 0.0;
  if (disp > 0.05 && gChroma > 0.0) {
    float localChroma = gChroma * (0.45 + 0.90 * edgeT * edgeT + 0.95 * corner4);
    float2 spR = sp + nrm * disp * localChroma;
    float2 spB = sp - nrm * disp * localChroma;
    float3 a = SampleRaw(spR);
    float3 m = SampleRaw(sp);
    float3 b = SampleRaw(spB);
    // 与 CPU 同方向：R 取 +chroma（a.b）、G 取中间（m.g）、B 取 -chroma（b.r）
    c = float3(a.b, m.g, b.r);
    if (sharpMix > 0.001) {
      float3 sa = SampleSharpRaw(spR);
      float3 sm = SampleSharpRaw(sp);
      float3 sb = SampleSharpRaw(spB);
      c = lerp(c, float3(sa.b, sm.g, sb.r), sharpMix);
    }
  } else {
    c = SampleRaw(sp).bgr;
    if (sharpMix > 0.001) {
      c = lerp(c, SampleSharpRaw(sp).bgr, sharpMix);
    }
  }

  // ---- 2. 线性光单次 Rec.709 饱和度提鲜 + 清澈水晶透射（零冷蓝偏色）----
  float lumLin = dot(c, float3(0.2126, 0.7152, 0.0722));
  c = max(0.0, lerp(lumLin.xxx, c, gSat)) * gBright;
  float sLum = LinToSrgb1(lumLin);
  float transLin = saturate(1.0 - 0.36 * sLum * sLum);
  float darkWeight = saturate(1.0 - sLum * 3.5);
  float darkFloorLin = 0.018 * darkWeight * darkWeight;
  c = c * transLin + darkFloorLin;

  float rad = radians(gLightAngle);
  float2 L = float2(cos(rad), sin(rad));
  float vT = i.uv.y;
  float tintA = lerp(gTintTop, gTintBottom, vT);
  float wide = max(1.0, gBand * 1.5);
  // 纯净水晶表面反光与克制白纱（收薄塑料白雾）
  float u = i.uv.x;
  float arc = vT + 0.42f * u - 0.22f * u * u;
  float sky = saturate(1.0f - arc * 1.65f);
  float strip = saturate(1.0f - abs(arc - 0.28f) * 6.5f);
  float pool = saturate((vT + 0.48f * u - 0.86f) * 1.65f);
  float reflection = gGlowStrength *
                     (1.45f * sky * sky + 0.72f * strip * strip + 0.85f * pool * pool);
  float veil = saturate(0.28 * tintA + 0.07 * reflection);
  c = lerp(c, float3(1.0, 1.0, 1.0), veil);

  // 液态厚壁内缘暗槽
  float d = dist / gRimPx;
  float facing = dot(nrm, L);
  float back = saturate(-facing);
  float groove = smoothstep(0.75, 1.55, d) * (1.0 - smoothstep(1.55, 3.45, d));
  float shadow = saturate(1.0f - dist / max(gShadowH, 1.0));
  float grooveWeight = 0.52 + 0.44 * back + 0.24 * corner4;
  float keep = max(0.86, 1.0 - gShadowA *
               (0.52 * groove * grooveWeight + 0.45 * shadow * shadow * (0.14 + 0.46 * back)));
  c *= keep;

  // 菲涅尔掠射清辉 + 迎光天光 + 对角角部焦散反弹（纯白水晶光泽）
  float skyEdge = saturate(1.0f - dist / max(gGlowW, 1.0));
  float lower = saturate(1.0f - (gSize.y - p.y) / max(gBounceH, 1.0));
  float focus = saturate(1.0f - abs(d - 2.85f) * 0.38f);
  float graze = saturate(1.0f - dist / wide);
  float cornerGain = 1.0 + 0.48 * corner4;
  float scatter = saturate(0.30f * (
      0.22f * graze * graze * (0.18f + 0.82f * facing * facing) * cornerGain
      + gGlowStrength * 1.15f * skyEdge * skyEdge * saturate(facing) * cornerGain
      + gBounceStrength * (0.36f * lower * lower + 1.55f * focus * focus * back * back * cornerGain)));
  c = lerp(c, float3(1.0, 1.0, 1.0), scatter);

  // 斜对角聚光镜面环（与 CPU RimAlphaAtDir 同源）
  float ndl = saturate(facing);
  float pri = (ndl * ndl) * (0.64 + 0.66 * corner4);
  float sec = (back * back * back) * (0.16 + 0.26 * corner4);
  float dirGlow = gRimAmbient * 0.35 + (1.0 - gRimAmbient * 0.35) * saturate(pri + sec);
  float bandMask = smoothstep(0.0, gRimPx * 0.35, dist)
                 * (1.0 - smoothstep(gRimPx * 0.35, gRimPx * 1.25, dist));
  float knifeEdge = 1.0 - smoothstep(0.0, gRimPx * 0.65, abs(dist));
  float amp = lerp(gRimFloor * 0.55, gRimStrength, dirGlow);
  float topBias = (nrm.y < 0.0) ? 1.0 : 0.62;
  float sheen = (0.08 + 0.78 * amp) * (0.52 + 0.48 * topBias * (0.42 + 0.58 * corner4));
  float knife = knifeEdge * (0.09 + 0.72 * saturate(pri * 1.05 + sec * 0.75));
  float rimA = saturate(sheen * bandMask + knife);
  c = lerp(c, float3(1.0, 1.0, 1.0), rimA);

  // ---- 8. 线性光 → sRGB 输出（预乘；折射边带密封消重影，中心保 baseAlpha 真透与 1/255 命中保底）----
  float bevelSeal = smoothstep(0.08, 0.78, edgeT) * (0.60 + 0.34 * saturate(gBaseAlpha / 0.35));
  float edgeA = max(rimA, bevelSeal);
  float hitFloor = (cov >= 0.5) ? (1.0 / 255.0) : 0.0;
  float alpha = max(hitFloor, cov * (gBaseAlpha + (1.0 - gBaseAlpha) * edgeA));
  float3 srgb = LinToSrgb3(c);
  float3 rgb = (gPad.x < 0.5) ? srgb.bgr : srgb;
  return float4(rgb * alpha, alpha);
}
)HLSL";

// 与 HLSL 的 cbuffer 逐字段对应（32 个 float = 128 字节，16 字节对齐）
struct GlassCB {
  float size[2];        float radius;        float power;
  float glassOrigin[2]; float backdropOrigin[2];
  float backdropSize[2];float band;          float peak;
  float falloff;        float chroma;        float rimPx;          float rimStrength;
  float rimFloor;       float rimAmbient;    float lightAngle;     float bounceStrength;
  float bounceH;        float glowStrength;  float glowW;          float shadowA;
  float shadowH;        float tintTop;       float tintBottom;     float sat;
  float bright;         float baseAlpha;     float pad0;           float pad1;
};
static_assert(sizeof(GlassCB) == 128, "cbuffer 必须与 HLSL 布局一致");

}  // namespace

GpuGlassParams ParamsFromLook(const PlateSpec& spec, const RECT& glassScreen,
                             const RECT& backdropScreen) {
  const theme::GlassLook& l = spec.look;
  const float s = spec.scale;
  GpuGlassParams p;
  p.w = spec.w;
  p.h = spec.h;
  p.radiusPx = spec.radiusPx;
  p.squirclePower = l.geo.squirclePower;
  p.bandPx = l.lens.bandDip * s;
  p.peakPx = l.lens.peakDispDip * s;
  p.falloff = l.lens.falloff;
  p.chroma = l.lens.chroma;
  p.rimPx = std::max(1.6f, l.spec.rimDip * s * 0.95f);
  p.rimStrength = l.spec.rimStrength;
  p.rimFloor = l.spec.rimFloor;
  p.rimAmbient = l.spec.ambient;
  p.lightAngleDeg = l.spec.lightAngleDeg + std::clamp(spec.lightShiftDeg, -28.0f, 28.0f);
  p.bounceStrength = l.spec.bounceStrength;
  p.bounceHeightPx = l.spec.bounceHeightDip * s;
  p.innerGlowStrength = l.spec.innerGlowStrength;
  p.innerGlowWidthPx = l.spec.innerGlowWidthDip * s;
  p.innerShadowAlpha = l.shadow.innerShadowAlpha;
  p.innerShadowHeightPx = l.shadow.innerShadowHeightDip * s;
  p.tintTopA = l.tint.top.a;
  p.tintBottomA = l.tint.bottom.a;
  p.saturate = l.frost.saturate;
  p.brightness = l.frost.brightness;
  p.baseAlpha = 1.0f;            // 有背板 ⇒ 不透明贴图（与 CPU 版一致）
  p.glassScreen = glassScreen;
  p.backdropScreen = backdropScreen;
  return p;
}

struct GpuGlass::Impl {
  ComPtr<ID3D11Device> dev;
  ComPtr<ID3D11DeviceContext> ctx;
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps;
  ComPtr<ID3D11Buffer> cb;
  ComPtr<ID3D11SamplerState> smp;
  ComPtr<ID3D11Texture2D> bgTex;
  ComPtr<ID3D11ShaderResourceView> bgSrv;
  int bgW = 0, bgH = 0;
  ComPtr<ID3D11Texture2D> sharpTex;
  ComPtr<ID3D11ShaderResourceView> sharpSrv;
  int sharpW = 0, sharpH = 0;
  bool useSharp_ = false;
  ComPtr<ID3D11Texture2D> rtTex;
  ComPtr<ID3D11RenderTargetView> rtRtv;
  int rtW = 0, rtH = 0;
  bool extDevice_ = false;            // G4：设备外部注入（InitOnDevice）
  ID3D11RenderTargetView* extRtv_ = nullptr;   // RenderToRtv 的调用方 RT（仅当次 Draw 有效）
  bool swapOut_ = false;              // true = 真 B8G8R8A8 RT 通道序（DComp surface）
  float vpX_ = 0.0f, vpY_ = 0.0f;     // tile 内 viewport 偏移（partial BeginDraw）
  std::wstring err;

  bool CompileShaders();
  bool EnsureBackdrop(int w, int h);
  bool EnsureSharpBackdrop(int w, int h);
  bool EnsureRT(int w, int h);
  bool Draw(const GpuGlassParams& p);
};

bool GpuGlass::Impl::CompileShaders() {
  UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
  const size_t len = std::strlen(kGlassHlsl);
  ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
  HRESULT hr = D3DCompile(kGlassHlsl, len, "gpu-glass.hlsl", nullptr, nullptr, "VSMain", "vs_5_0",
                          flags, 0, vsBlob.GetAddressOf(), errBlob.GetAddressOf());
  if (FAILED(hr)) {
    err = L"VS 编译失败: " + BlobText(errBlob.Get());
    return false;
  }
  errBlob.Reset();
  hr = D3DCompile(kGlassHlsl, len, "gpu-glass.hlsl", nullptr, nullptr, "PSMain", "ps_5_0", flags, 0,
                  psBlob.GetAddressOf(), errBlob.GetAddressOf());
  if (FAILED(hr)) {
    err = L"PS 编译失败: " + BlobText(errBlob.Get());
    return false;
  }
  if (FAILED(dev->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr,
                                     vs.GetAddressOf())) ||
      FAILED(dev->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr,
                                    ps.GetAddressOf()))) {
    err = L"Create*Shader 失败";
    return false;
  }
  return true;
}

bool GpuGlass::Impl::EnsureBackdrop(int w, int h) {
  if (bgTex && bgW == w && bgH == h) return true;
  bgSrv.Reset();
  bgTex.Reset();
  D3D11_TEXTURE2D_DESC d{};
  d.Width = (UINT)w;
  d.Height = (UINT)h;
  d.MipLevels = 1;
  d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;   // BGRA 字节序，硬件先解码线性光再双线性插值
  d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DYNAMIC;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, bgTex.GetAddressOf()))) {
    err = L"背板纹理创建失败";
    return false;
  }
  if (FAILED(dev->CreateShaderResourceView(bgTex.Get(), nullptr, bgSrv.GetAddressOf()))) {
    err = L"背板 SRV 创建失败";
    return false;
  }
  bgW = w;
  bgH = h;
  return true;
}

bool GpuGlass::Impl::EnsureSharpBackdrop(int w, int h) {
  if (sharpTex && sharpW == w && sharpH == h) return true;
  sharpSrv.Reset();
  sharpTex.Reset();
  D3D11_TEXTURE2D_DESC d{};
  d.Width = (UINT)w;
  d.Height = (UINT)h;
  d.MipLevels = 1;
  d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
  d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DYNAMIC;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, sharpTex.GetAddressOf()))) {
    err = L"边缘背板纹理创建失败";
    return false;
  }
  if (FAILED(dev->CreateShaderResourceView(sharpTex.Get(), nullptr, sharpSrv.GetAddressOf()))) {
    err = L"边缘背板 SRV 创建失败";
    return false;
  }
  sharpW = w;
  sharpH = h;
  return true;
}

bool GpuGlass::Impl::EnsureRT(int w, int h) {
  if (rtTex && rtW == w && rtH == h) return true;
  rtRtv.Reset();
  rtTex.Reset();
  D3D11_TEXTURE2D_DESC d{};
  d.Width = (UINT)w;
  d.Height = (UINT)h;
  d.MipLevels = 1;
  d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DEFAULT;
  d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  const HRESULT hrRT = dev->CreateTexture2D(&d, nullptr, rtTex.GetAddressOf());
  if (FAILED(hrRT)) {
    err = L"RT 纹理创建失败";
    return false;
  }
  if (FAILED(dev->CreateRenderTargetView(rtTex.Get(), nullptr, rtRtv.GetAddressOf()))) {
    err = L"RTV 创建失败";
    return false;
  }
  rtW = w;
  rtH = h;
  return true;
}

bool GpuGlass::Impl::Draw(const GpuGlassParams& p) {
  if (!ps || !(extRtv_ || rtRtv) || !bgSrv) return false;
  GlassCB data{};
  data.size[0] = (float)p.w;
  data.size[1] = (float)p.h;
  data.radius = p.radiusPx;
  data.power = p.squirclePower;
  data.glassOrigin[0] = (float)p.glassScreen.left;
  data.glassOrigin[1] = (float)p.glassScreen.top;
  data.backdropOrigin[0] = (float)p.backdropScreen.left;
  data.backdropOrigin[1] = (float)p.backdropScreen.top;
  data.backdropSize[0] = (float)(p.backdropScreen.right - p.backdropScreen.left);
  data.backdropSize[1] = (float)(p.backdropScreen.bottom - p.backdropScreen.top);
  data.band = p.bandPx;
  data.peak = p.peakPx;
  data.falloff = p.falloff;
  data.chroma = p.chroma;
  data.rimPx = std::max(0.6f, p.rimPx);
  data.rimStrength = p.rimStrength;
  data.rimFloor = p.rimFloor;
  data.rimAmbient = p.rimAmbient;
  data.lightAngle = p.lightAngleDeg;
  data.bounceStrength = p.bounceStrength;
  data.bounceH = p.bounceHeightPx;
  data.glowStrength = p.innerGlowStrength;
  data.glowW = p.innerGlowWidthPx;
  data.shadowA = p.innerShadowAlpha;
  data.shadowH = p.innerShadowHeightPx;
  data.tintTop = p.tintTopA;
  data.tintBottom = p.tintBottomA;
  data.sat = p.saturate;
  data.bright = p.brightness;
  data.baseAlpha = p.baseAlpha;
  data.pad0 = swapOut_ ? 1.0f : 0.0f;
  data.pad1 = (useSharp_ && sharpSrv) ? std::clamp(p.lensSharpMix, 0.0f, 1.0f) : 0.0f;
  ctx->UpdateSubresource(cb.Get(), 0, nullptr, &data, 0, 0);

  ID3D11RenderTargetView* rtv = extRtv_ ? extRtv_ : rtRtv.Get();
  ctx->OMSetRenderTargets(1, &rtv, nullptr);
  const D3D11_VIEWPORT vp{vpX_, vpY_, (float)p.w, (float)p.h, 0.0f, 1.0f};
  ctx->RSSetViewports(1, &vp);
  ctx->IASetInputLayout(nullptr);
  ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ID3D11Buffer* cbs = cb.Get();
  ctx->VSSetConstantBuffers(0, 1, &cbs);
  ctx->PSSetConstantBuffers(0, 1, &cbs);
  ctx->VSSetShader(vs.Get(), nullptr, 0);
  ctx->PSSetShader(ps.Get(), nullptr, 0);
  ID3D11ShaderResourceView* srvs[2] = {
      bgSrv.Get(), (useSharp_ && sharpSrv) ? sharpSrv.Get() : bgSrv.Get()};
  ctx->PSSetShaderResources(0, 2, srvs);
  ID3D11SamplerState* samp = smp.Get();
  ctx->PSSetSamplers(0, 1, &samp);
  ctx->Draw(3, 0);
  // 解绑，避免下一帧 SRV/RT 冲突
  ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
  ctx->PSSetShaderResources(0, 2, none);
  ID3D11RenderTargetView* noRtv[1] = {nullptr};
  ctx->OMSetRenderTargets(1, noRtv, nullptr);
  return true;
}

GpuGlass::~GpuGlass() { Shutdown(); }

bool GpuGlass::ready() const { return impl_ && impl_->ps; }

const std::wstring& GpuGlass::lastError() const {
  static const std::wstring kEmpty;
  return impl_ ? impl_->err : kEmpty;
}

bool GpuGlass::Init(std::wstring* err) {
  if (impl_ && impl_->ps) return true;
  if (!impl_) impl_ = new Impl();
  Impl* m = impl_;

  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                              D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
  D3D_FEATURE_LEVEL got{};
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, want,
                                 ARRAYSIZE(want), D3D11_SDK_VERSION, m->dev.GetAddressOf(), &got,
                                 m->ctx.GetAddressOf());
  if (FAILED(hr)) {
    // 没有独显/被远程桌面挡掉时退 WARP：慢，但**能跑、能出图、能对照**
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, want, ARRAYSIZE(want),
                           D3D11_SDK_VERSION, m->dev.GetAddressOf(), &got, m->ctx.GetAddressOf());
  }
  if (FAILED(hr)) {
    m->err = L"D3D11CreateDevice 失败 hr=" + std::to_wstring((long)hr);
    if (err) *err = m->err;
    return false;
  }
  Log::Info(L"GpuGlass: D3D11 就绪 featureLevel=" + std::to_wstring((int)got) +
            L"(11_1=45057, 11_0=45056, 10_1=41217)");

  if (!m->CompileShaders()) {
    if (err) *err = m->err;
    return false;
  }
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = sizeof(GlassCB);
  bd.Usage = D3D11_USAGE_DEFAULT;
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  if (FAILED(m->dev->CreateBuffer(&bd, nullptr, m->cb.GetAddressOf()))) {
    m->err = L"常量缓冲创建失败";
    if (err) *err = m->err;
    return false;
  }
  D3D11_SAMPLER_DESC sd{};
  sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  sd.MaxLOD = D3D11_FLOAT32_MAX;
  if (FAILED(m->dev->CreateSamplerState(&sd, m->smp.GetAddressOf()))) {
    m->err = L"采样器创建失败";
    if (err) *err = m->err;
    return false;
  }
  return true;
}

void GpuGlass::Shutdown() {
  if (!impl_) return;
  delete impl_;
  impl_ = nullptr;
}

bool GpuGlass::RenderToCpu(const GpuGlassParams& p, const uint8_t* backdrop, int bw, int bh,
                           int bstride, std::vector<uint8_t>* outBgra, std::wstring* err) {
  if (!outBgra || !backdrop || bw <= 0 || bh <= 0 || p.w <= 0 || p.h <= 0) return false;
  // 2026-11-01：行距必须容得下一行 —— 否则下面的逐行 memcpy 会越界读调用方缓冲。
  //   同功能的 Material.cpp / BackdropView::valid() 都有这条校验，只有这里漏了。
  if (bstride < bw * 4) {
    if (err) *err = L"背板行距小于一行的字节数（bstride < bw*4）";
    return false;
  }
  if (!Init(err)) return false;
  Impl* m = impl_;
  if (!m->EnsureBackdrop(bw, bh) || !m->EnsureRT(p.w, p.h)) {
    if (err) *err = m->err;
    return false;
  }
  // 上传背板（DYNAMIC 纹理用 Map/写，比 UpdateSubresource 更适合每帧变化）
  D3D11_MAPPED_SUBRESOURCE map{};
  if (FAILED(m->ctx->Map(m->bgTex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
    m->err = L"背板 Map 失败";
    if (err) *err = m->err;
    return false;
  }
  for (int y = 0; y < bh; ++y) {
    std::memcpy((uint8_t*)map.pData + (size_t)y * map.RowPitch,
                backdrop + (size_t)y * (size_t)bstride, (size_t)bw * 4);
  }
  m->ctx->Unmap(m->bgTex.Get(), 0);

  m->useSharp_ = false;
  if (p.sharpBackdrop && p.sharpW > 0 && p.sharpH > 0 && p.sharpStride >= p.sharpW * 4 &&
      p.lensSharpMix > 0.001f) {
    if (!m->EnsureSharpBackdrop(p.sharpW, p.sharpH)) {
      if (err) *err = m->err;
      return false;
    }
    D3D11_MAPPED_SUBRESOURCE smap{};
    if (SUCCEEDED(m->ctx->Map(m->sharpTex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &smap))) {
      for (int y = 0; y < p.sharpH; ++y) {
        std::memcpy((uint8_t*)smap.pData + (size_t)y * smap.RowPitch,
                    p.sharpBackdrop + (size_t)y * (size_t)p.sharpStride, (size_t)p.sharpW * 4);
      }
      m->ctx->Unmap(m->sharpTex.Get(), 0);
      m->useSharp_ = true;
    }
  }

  const bool drawn = m->Draw(p);
  m->useSharp_ = false;
  if (!drawn) {
    if (err) *err = m->err;
    return false;
  }

  // 回读（**只有探针/对照用**；产品路径走 RenderToTexture，全程显存）
  D3D11_TEXTURE2D_DESC d{};
  m->rtTex->GetDesc(&d);
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.MiscFlags = 0;
  ComPtr<ID3D11Texture2D> staging;
  if (FAILED(m->dev->CreateTexture2D(&d, nullptr, staging.GetAddressOf()))) {
    m->err = L"staging 纹理创建失败";
    if (err) *err = m->err;
    return false;
  }
  m->ctx->CopyResource(staging.Get(), m->rtTex.Get());
  D3D11_MAPPED_SUBRESOURCE rm{};
  if (FAILED(m->ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &rm))) {
    m->err = L"RT 回读失败";
    if (err) *err = m->err;
    return false;
  }
  outBgra->assign((size_t)p.w * (size_t)p.h * 4, 0);
  for (int y = 0; y < p.h; ++y) {
    // RT 格式 R8G8B8A8 且写入时就按 BGRA 排（见 PSMain 的 .bgr）⇒ 逐字节直拷
    std::memcpy(outBgra->data() + (size_t)y * (size_t)p.w * 4,
                (const uint8_t*)rm.pData + (size_t)y * rm.RowPitch, (size_t)p.w * 4);
  }
  m->ctx->Unmap(staging.Get(), 0);
  return true;
}

bool GpuGlass::RenderToTexture(const GpuGlassParams& p, ID3D11Texture2D* backdrop, int backdropW,
                               int backdropH, ID3D11Texture2D** outTex, bool swapOut,
                               std::wstring* err) {
  if (!backdrop || !outTex || p.w <= 0 || p.h <= 0) return false;
  if (!Init(err)) return false;
  Impl* m = impl_;
  if (!m->EnsureRT(p.w, p.h)) {
    if (err) *err = m->err;
    return false;
  }
  // 背板直接包一个 SRV（**零拷贝**：duplication 帧本来就在显存里）
  m->bgSrv.Reset();
  m->bgTex.Reset();
  m->bgW = backdropW;
  m->bgH = backdropH;
  m->swapOut_ = swapOut;   // G4：DComp surface（R8G8B8A8）= 真 RGB 通道序；探针回读 = 旧序
  if (FAILED(m->dev->CreateShaderResourceView(backdrop, nullptr, m->bgSrv.GetAddressOf()))) {
    m->err = L"背板 SRV（零拷贝）创建失败";
    if (err) *err = m->err;
    return false;
  }
  if (!m->Draw(p)) {
    if (err) *err = m->err;
    return false;
  }
  m->rtTex->AddRef();
  *outTex = m->rtTex.Get();
  return true;
}

bool GpuGlass::InitOnDevice(::ID3D11Device* dev, std::wstring* err) {
  if (!dev) {
    if (err) *err = L"设备为空";
    return false;
  }
  if (impl_ && impl_->ps) return true;
  if (!impl_) impl_ = new Impl();
  Impl* m = impl_;
  if (m->extDevice_ && m->ps) return true;
  m->dev = dev;
  dev->GetImmediateContext(m->ctx.GetAddressOf());
  m->extDevice_ = true;
  if (!m->CompileShaders()) {
    if (err) *err = m->err;
    return false;
  }
  Log::Info(L"GpuGlass: 外部设备模式（DComp 同设备，零拷贝）");
  return true;
}

bool GpuGlass::RenderToRtv(const GpuGlassParams& p, ::ID3D11ShaderResourceView* bgSrv,
                           ::ID3D11RenderTargetView* rtv, bool swapOut, float vpX, float vpY,
                           std::wstring* err) {
  if (!bgSrv || !rtv || p.w <= 0 || p.h <= 0) {
    if (err) *err = L"RenderToRtv 参数为空";
    return false;
  }
  if (!impl_ || !impl_->ps) {
    if (err) *err = L"GpuGlass 未初始化（先 InitOnDevice/Init）";
    return false;
  }
  Impl* m = impl_;
  m->bgSrv = bgSrv;    // 当帧 SRV（调用方持有纹理）
  m->bgW = 0;
  m->bgH = 0;
  m->extRtv_ = rtv;
  m->swapOut_ = swapOut;
  m->vpX_ = vpX;
  m->vpY_ = vpY;
  const bool ok = m->Draw(p);
  m->extRtv_ = nullptr;
  m->bgSrv.Reset();
  if (!ok) {
    if (err) *err = m->err;
    return false;
  }
  return true;
}

}  // namespace mf
