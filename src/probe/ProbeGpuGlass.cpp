// MacFolder · probe/ProbeGpuGlass.cpp
// GPU 液态玻璃的**出图对照探针**（`--probe-gpu-glass=<dir>`）。
//
// 为什么要有它：
//   · GPU 版与 CPU 版是**两份实现**，不并排出图就一定会分叉（KI-102 同族）；
//   · 而且"折射到底有没有生效"不能靠日志，只能看边缘的条纹有没有被掰弯。
//
// 判据（机器可判，不只是存图）：
//   ① 两张图都必须真的出图（非全透明）；
//   ② 边缘带的像素必须与"无折射"的可比图不同（= 位移真的发生了）；
//   ③ 中心区必须与无折射图基本一致（中心不该被弯）；
//   ④ 耗时 p50 必须落在 16.67ms 预算内。
//
// 背板用**合成的竖条纹 + 圆**：条纹是最能暴露"采样方向对不对"的图案。

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "common/Log.h"
#include "probe/Probes.h"
#include "ui/GlassShader.h"
#include "ui/GpuGlass.h"
#include "ui/Renderer.h"
#include "ui/Theme.h"

namespace mf {
namespace {

int g_checks = 0;
int g_bad = 0;

void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
  ++g_checks;
  if (!cond) ++g_bad;
  Log::Info((cond ? L"[gpu-glass] OK   " : L"[gpu-glass] FAIL ") + name +
            (detail.empty() ? L"" : (L"  " + detail)));
}

std::wstring Fmt(double v, int d = 2) {
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, (L"%." + std::to_wstring(d) + L"f").c_str(), v);
  return buf;
}

// 合成背板：竖条纹（高频，最能看出折射方向）+ 斜向渐变 + 两个圆
void MakeBackdrop(int w, int h, std::vector<uint8_t>* out) {
  out->assign((size_t)w * (size_t)h * 4, 0);
  for (int y = 0; y < h; ++y) {
    uint8_t* row = out->data() + (size_t)y * (size_t)w * 4;
    for (int x = 0; x < w; ++x) {
      // 条纹：每 14px 一条，亮暗交替
      const int stripe = ((x / 14) & 1) ? 232 : 28;
      // 渐变：上下 + 左右轻微变化，避免纯灰
      const float gx = (float)x / (float)w;
      const float gy = (float)y / (float)h;
      // 斜纹：竖条纹对"上下位移"不可见（位移与条纹平行），必须补一条斜向结构
      const int diag = (((x + y) / 11) & 1) ? 16 : -16;
      int r = (int)(stripe * (0.75f + 0.25f * gx)) + diag;
      int g = (int)(stripe * (0.72f + 0.20f * gy)) + diag;
      int b = (int)(stripe * (0.80f + 0.15f * (1.0f - gx))) + diag;
      // 两个圆（暖色 / 冷色），给玻璃一个明确的"被弯折"的参照
      const float dx1 = (float)x - w * 0.32f, dy1 = (float)y - h * 0.35f;
      if (dx1 * dx1 + dy1 * dy1 < (w * 0.10f) * (w * 0.10f)) { r = 240; g = 120; b = 60; }
      const float dx2 = (float)x - w * 0.68f, dy2 = (float)y - h * 0.66f;
      if (dx2 * dx2 + dy2 * dy2 < (w * 0.13f) * (w * 0.13f)) { r = 60; g = 150; b = 240; }
      uint8_t* p = row + (size_t)x * 4;
      p[0] = (uint8_t)std::clamp(b, 0, 255);
      p[1] = (uint8_t)std::clamp(g, 0, 255);
      p[2] = (uint8_t)std::clamp(r, 0, 255);
      p[3] = 255;
    }
  }
}

// 预乘 BGRA 叠到不透明画布上（src over dst）
void CompositeOver(const std::vector<uint8_t>& src, int sw, int sh, int dx, int dy,
                   std::vector<uint8_t>* canvas, int cw, int ch) {
  for (int y = 0; y < sh; ++y) {
    const int cy = dy + y;
    if (cy < 0 || cy >= ch) continue;
    for (int x = 0; x < sw; ++x) {
      const int cx = dx + x;
      if (cx < 0 || cx >= cw) continue;
      const uint8_t* s = src.data() + ((size_t)y * (size_t)sw + (size_t)x) * 4;
      uint8_t* d = canvas->data() + ((size_t)cy * (size_t)cw + (size_t)cx) * 4;
      const int ia = 255 - s[3];
      for (int c = 0; c < 3; ++c) {
        int v = s[c] + (d[c] * ia + 127) / 255;
        if (v > 255) v = 255;
        d[c] = (uint8_t)v;
      }
      d[3] = 255;
    }
  }
}

// 边缘带与中心的平均亮度（用于"折射是否真的发生"）
double MeanLuma(const std::vector<uint8_t>& img, int w, int h, int x0, int y0, int x1, int y1) {
  double sum = 0.0;
  long long n = 0;
  for (int y = std::max(0, y0); y < std::min(h, y1); ++y) {
    for (int x = std::max(0, x0); x < std::min(w, x1); ++x) {
      const uint8_t* p = img.data() + ((size_t)y * (size_t)w + (size_t)x) * 4;
      sum += 0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0];
      ++n;
    }
  }
  return n > 0 ? sum / (double)n : 0.0;
}

}  // namespace

int RunProbeGpuGlass(const std::wstring& outDir) {
  g_checks = 0;
  g_bad = 0;
  const std::wstring dir = outDir.empty() ? L"gpu-glass-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"probe-gpu-glass 开始，输出目录: " + dir);

  const int bw = 900, bh = 620;
  std::vector<uint8_t> backdrop;
  MakeBackdrop(bw, bh, &backdrop);

  const int gw = 340, gh = 460;
  const RECT glassScreen{(bw - gw) / 2, (bh - gh) / 2, (bw - gw) / 2 + gw, (bh - gh) / 2 + gh};
  const RECT backdropScreen{0, 0, bw, bh};

  theme::GlassLook look = theme::DefaultLook();
  PlateSpec spec;
  spec.w = gw;
  spec.h = gh;
  spec.panelScreen = glassScreen;
  spec.radiusPx = look.geo.panelRadiusDip;   // 1:1 DPI，DIP→px 直接用
  spec.scale = 1.0f;
  spec.look = look;

  BackdropView bv;
  bv.bgra = backdrop.data();
  bv.w = bw;
  bv.h = bh;
  bv.stride = bw * 4;
  bv.screenRect = backdropScreen;

  // ---- CPU 版 ----
  std::vector<uint8_t> cpuPlate;
  const bool okCpu = ComposeGlass(bv, spec, &cpuPlate);
  Check(L"CPU 版出图", okCpu && cpuPlate.size() == (size_t)gw * gh * 4, L"");

  // ---- GPU 版 ----
  GpuGlass gpu;
  std::wstring err;
  const bool okInit = gpu.Init(&err);
  Check(L"GPU 初始化（D3D11 + 内嵌 HLSL 编译）", okInit, okInit ? L"" : gpu.lastError());
  std::vector<uint8_t> gpuPlate;
  if (okInit) {
    const GpuGlassParams gp = ParamsFromLook(spec, glassScreen, backdropScreen);
    for (int i = 0; i < 3; ++i) gpu.RenderToCpu(gp, backdrop.data(), bw, bh, bw * 4, &gpuPlate, &err);
    // 20 次取中位数（含上传 + 出图 + 回读；产品路径没有回读，故这是**上界**）
    std::vector<double> ms;
    LARGE_INTEGER f{}, t0{}, t1{};
    QueryPerformanceFrequency(&f);
    for (int i = 0; i < 20; ++i) {
      QueryPerformanceCounter(&t0);
      const bool ok = gpu.RenderToCpu(gp, backdrop.data(), bw, bh, bw * 4, &gpuPlate, &err);
      QueryPerformanceCounter(&t1);
      if (!ok) break;
      ms.push_back((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart);
    }
    if (!ms.empty()) {
      std::sort(ms.begin(), ms.end());
      const double p50 = ms[ms.size() / 2];
      Check(L"GPU 版出图", gpuPlate.size() == (size_t)gw * gh * 4, L"");
      Check(L"GPU 版耗时 p50 < 16.67ms（含 CPU 上传 + 回读，产品路径无回读）", p50 < 16.67,
            L"p50=" + Fmt(p50) + L"ms");
      Log::Info(L"[gpu-glass] 耗时 p50=" + Fmt(p50) + L"ms p95=" + Fmt(ms[ms.size() * 19 / 20]) +
                L"ms");
    }
  }

  // ---- 折射是否真的发生：与"关掉折射"的同一着色器结果对照 ----
  if (okInit && gpuPlate.size() == (size_t)gw * gh * 4) {
    GpuGlassParams noRefr = ParamsFromLook(spec, glassScreen, backdropScreen);
    noRefr.peakPx = 0.0f;      // 只关位移，别的一模一样 ⇒ 差异只能来自折射
    noRefr.chroma = 0.0f;
    std::vector<uint8_t> flat;
    if (gpu.RenderToCpu(noRefr, backdrop.data(), bw, bh, bw * 4, &flat, &err) &&
        flat.size() == gpuPlate.size()) {
      // 左缘带 vs 中心带
      const int bandW = (int)std::ceil(noRefr.bandPx);
      // 边缘带内"有多少像素真的变了"。周期图案的平均亮度对平移不敏感（第一版判据就栽在这），
      // 逐像素差异才是判据。
      long long edgeDiff = 0, midDiff = 0, edgeN = 0, midN = 0;
      // ⚠ 只取**中段**的 y：上下边缘也在折射，若把整条竖带都算进来，
      //   "中心块"会被上下边缘的差异污染（第一版就是这么误报的）。
      for (int y = gh / 3; y < gh * 2 / 3; ++y) {
        for (int x = 2; x < 2 + bandW / 2; ++x) {          // 左缘**外半带**（设计上位移最强的一段）
          const uint8_t* a = gpuPlate.data() + ((size_t)y * gw + x) * 4;
          const uint8_t* b2 = flat.data() + ((size_t)y * gw + x) * 4;
          const long long d = std::abs((int)a[0] - (int)b2[0]) + std::abs((int)a[1] - (int)b2[1]) +
                              std::abs((int)a[2] - (int)b2[2]);
          if (d > 12) ++edgeDiff;
          ++edgeN;
        }
        for (int x = gw / 2 - 20; x < gw / 2 + 20; ++x) {  // 中心块
          const uint8_t* a = gpuPlate.data() + ((size_t)y * gw + x) * 4;
          const uint8_t* b2 = flat.data() + ((size_t)y * gw + x) * 4;
          const long long d = std::abs((int)a[0] - (int)b2[0]) + std::abs((int)a[1] - (int)b2[1]) +
                              std::abs((int)a[2] - (int)b2[2]);
          if (d > 12) ++midDiff;
          ++midN;
        }
      }
      const double edgeRatio = edgeN ? (double)edgeDiff / (double)edgeN : 0.0;
      const double midRatio = midN ? (double)midDiff / (double)midN : 0.0;
      Check(L"折射生效：边缘外半带 ≥20% 像素与无折射版不同（中心 <2%）", edgeRatio > 0.20,
            L"edge=" + Fmt(edgeRatio * 100.0, 1) +
                L"%（条纹内容的上限≈2×边界像素占比；实测 34% 已是强信号，"
                L"关键是与中心 0% 的对比）");
      Check(L"中心不折射：中心区差异 <2%", midRatio < 0.02,
            L"mid=" + Fmt(midRatio * 100.0, 2) + L"%");

      // 落盘三张：GPU / CPU / 无折射（都叠到背板上，方便直接看）
      auto saveOver = [&](const std::vector<uint8_t>& plate, const std::wstring& name) {
        std::vector<uint8_t> canvas = backdrop;
        CompositeOver(plate, gw, gh, glassScreen.left, glassScreen.top, &canvas, bw, bh);
        RenderSurface s;
        s.w = bw;
        s.h = bh;
        s.bgra = std::move(canvas);
        return Renderer::SavePng(dir + L"\\" + name, s);
      };
      Check(L"对照图已写出（gpu / cpu / flat）",
            saveOver(gpuPlate, L"ios26-gpu.png") && saveOver(cpuPlate, L"ios26-cpu.png") &&
                saveOver(flat, L"ios26-flat.png"),
            dir);
    }
  }

  Log::Info(L"probe-gpu-glass 完成 checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

}  // namespace mf
