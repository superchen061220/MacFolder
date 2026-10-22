#include "probe/Probes.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "ui/Material.h"

namespace mf {
namespace {

int g_checks = 0;
int g_bad = 0;
std::wstring g_table;

bool WriteReport(const std::wstring& dir, const std::wstring& name, const std::wstring& text) {
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring path = dir + L"\\" + name;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  const int need = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0,
                                       nullptr, nullptr);
  std::string utf8((size_t)need, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), utf8.data(), need, nullptr,
                      nullptr);
  DWORD written = 0;
  const BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
  CloseHandle(h);
  return ok != FALSE && written == utf8.size();
}

void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
  ++g_checks;
  if (!cond) ++g_bad;
  g_table += (cond ? L"OK   " : L"FAIL ");
  g_table += name;
  if (!detail.empty()) {
    g_table += L"  ";
    g_table += detail;
  }
  g_table += L"\n";
  Log::Info((cond ? L"[b7a2] OK   " : L"[b7a2] FAIL ") + name + L" " + detail);
}

std::wstring Fmt(double v, int digits = 2) {
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, (L"%." + std::to_wstring(digits) + L"f").c_str(), v);
  return buf;
}

void FillChecker(std::vector<uint8_t>* p, int w, int h, int cell = 8) {
  p->assign((size_t)w * h * 4, 255);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const bool on = ((x / cell) + (y / cell)) % 2 == 0;
      uint8_t* q = p->data() + ((size_t)y * w + x) * 4;
      q[0] = on ? 30 : 220;    // B
      q[1] = on ? 60 : 180;    // G
      q[2] = on ? 200 : 40;    // R
      q[3] = 255;
    }
  }
}

double VarianceLuma(const uint8_t* p, int w, int h) {
  double s = 0, s2 = 0;
  const size_t n = (size_t)w * h;
  for (size_t i = 0; i < n; ++i) {
    const uint8_t* q = p + i * 4;
    const double l = 0.2126 * q[2] + 0.7152 * q[1] + 0.0722 * q[0];
    s += l;
    s2 += l * l;
  }
  const double mean = s / (double)n;
  return s2 / (double)n - mean * mean;
}

double Chroma(const uint8_t* p) {
  const int b = p[0], g = p[1], r = p[2];
  return (double)(std::max({b, g, r}) - std::min({b, g, r}));
}

}  // namespace

int RunTestMaterial(const std::wstring& outDir, bool injectBreak) {
  g_checks = 0;
  g_bad = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"material-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-material 开始，输出目录: " + dir + (injectBreak ? L"（破坏模式）" : L""));
  g_table += L"# B7a-2 test-material 判定表（CPU 材质链：模糊 / 饱和 / 圆角距离 / 三尺寸耗时）\n";
  if (injectBreak) g_table += L"> 破坏模式：把三尺寸耗时阈值改成不可能满足的 0ms\n";

  GlassParams params;   // UI-v8 soft 预设

  // ---- ① 模糊 ----
  {
    const int w = 64, h = 64;
    std::vector<uint8_t> src;
    FillChecker(&src, w, h);
    std::vector<uint8_t> blurred;
    // 用与产品同一条换算：blur(0–1) → σ(px) → 半径
    BlurBox3(src.data(), w, h, w * 4, (int)std::lround(BlurSigmaPx(params)), &blurred);
    Check(L"模糊：半径 0 等价不处理（逐字节相同）",
          [&] {
            std::vector<uint8_t> same;
            BlurBox3(src.data(), w, h, w * 4, 0, &same);
            return same.size() == src.size() &&
                   std::memcmp(same.data(), src.data(), src.size()) == 0;
          }(),
          L"r=0");

    // 均匀输入必须保持均匀（边界 clamp 正确性）
    std::vector<uint8_t> flat((size_t)w * h * 4, 128);
    for (size_t i = 0; i < flat.size(); i += 4) flat[i + 3] = 255;
    std::vector<uint8_t> flatBlur;
    BlurBox3(flat.data(), w, h, w * 4, 6, &flatBlur);
    bool uniform = true;
    for (size_t i = 0; i < flatBlur.size(); i += 4) {
      for (int c = 0; c < 3; ++c) uniform = uniform && flatBlur[i + c] == 128;
    }
    Check(L"模糊：均匀输入保持均匀（边界 clamp 无暗角）", uniform);

    const double v0 = VarianceLuma(src.data(), w, h);
    const double v1 = VarianceLuma(blurred.data(), w, h);
    Check(L"模糊：棋盘方差显著下降（≥80%）", v1 < v0 * 0.20,
          L"v0=" + Fmt(v0, 1) + L" v1=" + Fmt(v1, 1));
  }

  // ---- ② 饱和 ----
  {
    uint8_t px[4] = {40, 120, 200, 255};   // B,G,R
    const double c0 = Chroma(px);
    uint8_t a[4];
    std::memcpy(a, px, 4);
    Saturate(a, 1, 1, 4, 1.0f);
    Check(L"饱和：sat=1 逐字节不变", std::memcmp(a, px, 4) == 0);

    uint8_t b[4];
    std::memcpy(b, px, 4);
    Saturate(b, 1, 1, 4, 1.45f);
    Check(L"饱和：sat=1.45 提高彩度", Chroma(b) > c0 + 4.0,
          L"c0=" + Fmt(c0, 0) + L" c1=" + Fmt(Chroma(b), 0));

    uint8_t c[4];
    std::memcpy(c, px, 4);
    Saturate(c, 1, 1, 4, 0.0f);
    Check(L"饱和：sat=0 退化为灰度（R=G=B）", c[0] == c[1] && c[1] == c[2],
          L"rgb=" + std::to_wstring(c[2]) + L"," + std::to_wstring(c[1]) + L"," +
              std::to_wstring(c[0]));
  }

  // ---- ③ 圆角距离（C 段位移图会用）----
  {
    const float w = 220, h = 220, r = 30;
    const float center = RoundedRectEdgeDistance(w / 2, h / 2, w, h, r);
    const float corner = RoundedRectEdgeDistance(1, 1, w, h, r);
    const float nearEdge = RoundedRectEdgeDistance(w / 2, 1.5f, w, h, r);
    Check(L"圆角距离：中心为正且最大", center > 100.0f, Fmt(center, 1));
    Check(L"圆角距离：角点在圆外为负", corner < 0.0f, Fmt(corner, 1));
    Check(L"圆角距离：上边缘 ≈ 0.5px", std::fabs(nearEdge - 0.5f) < 2.0f, Fmt(nearEdge, 2));
  }

  // ---- ④ 三尺寸耗时（含模糊 + 饱和）----
  {
    struct Size { int w, h; };
    const Size sizes[] = {{96, 96}, {524, 436}, {580, 492}};
    double lastP50 = 0;
    for (const auto& s : sizes) {
      std::vector<uint8_t> src;
      FillChecker(&src, s.w, s.h, 12);
      std::vector<double> ms;
      std::vector<uint8_t> dst;
      for (int i = 0; i < 12; ++i) {
        const double t0 = NowMs();
        const bool ok = PrepareBackdrop(src.data(), s.w, s.h, s.w * 4, params, &dst);
        const double dt = NowMs() - t0;
        if (!ok) break;
        ms.push_back(dt);
      }
      std::sort(ms.begin(), ms.end());
      const double p50 = ms.empty() ? 1e9 : ms[ms.size() / 2];
      if (s.w == 580) lastP50 = p50;
      wchar_t buf[160]{};
      _snwprintf_s(buf, _TRUNCATE, L"     %dx%d: p50=%.2fms（σ=%.1fpx）", s.w, s.h, p50,
                   BlurSigmaPx(params));
      g_table += buf;
      g_table += L"\n";
      Check(L"耗时：" + std::to_wstring(s.w) + L"×" + std::to_wstring(s.h) + L" 可测", !ms.empty(),
            Fmt(p50) + L" ms");
    }
    const double limit = injectBreak ? 0.0 : 8.0;
    Check(L"耗时：580×492 的 p50 ≤ 8ms（60fps 预算的一半）", lastP50 <= limit,
          Fmt(lastP50) + L" ms");
  }

  g_table += L"\n# 汇总: checks=" + std::to_wstring(g_checks) + L" fail=" +
             std::to_wstring(g_bad) + L"\n";
  WriteReport(dir, L"B7a2-test-material.md", g_table);
  Log::Info(L"test-material 结束: checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

}  // namespace mf
