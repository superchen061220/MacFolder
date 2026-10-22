#include "probe/Probes.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <string>
#include <utility>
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
  g_table += L"# B7a-2 test-material 判定表（CPU 材质链：模糊 / 饱和 / 圆角距离 / 折射位移 / 三尺寸耗时）\n";
  if (injectBreak) g_table += L"> 破坏模式：把三尺寸耗时阈值改成不可能满足的 0ms\n";

  GlassParams params;   // UI-v8 soft 预设

  // ---- ① 模糊 ----
  {
    const int w = 64, h = 64;
    std::vector<uint8_t> src;
    FillChecker(&src, w, h);
    std::vector<uint8_t> blurred;
    // 2026-10-22：与样板对齐 —— soft 的 blur=0.32 就是 SVG stdDeviation（px），
    //   产品换算后 σ≈0.32（**不是**旧实现的 7.7px 磨砂）。
    Check(L"模糊：soft 校准 = 样板的 0.32px（不是 24× 磨砂）",
          std::fabs(BlurSigmaPx(params) - 0.32f) < 0.05f, Fmt(BlurSigmaPx(params), 2) + L"px");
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

    // 算法本身仍要能糊：另用显式半径 6 验证方差下降（产品 soft 的 0.32px 本就不该糊）。
    std::vector<uint8_t> blurred6;
    BlurBox3(src.data(), w, h, w * 4, 6, &blurred6);
    const double v0 = VarianceLuma(src.data(), w, h);
    const double v1 = VarianceLuma(blurred6.data(), w, h);
    Check(L"模糊：半径 6 时棋盘方差显著下降（≥80%）", v1 < v0 * 0.20,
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

  // ---- ⑤ C 段（2026-10-22）：折射位移场 ----
  {
    const int w = 220, h = 220;
    const RECT panel{20, 20, 200, 200};   // 180×180，圆角 30
    GlassField f;
    const bool built = BuildGlassField(w, h, panel, 30.0f, params, &f);
    Check(L"C 位移场：构建成功", built && f.valid(),
          L"maxDisp=" + Fmt(f.maxDisp) + L"px");

    auto fieldAt = [&](int x, int y) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      return std::pair<float, float>{f.dx[i], f.dy[i]};
    };

    if (built && f.valid()) {
      // 中心：远离折射带 ⇒ 恒等
      {
        const auto d = fieldAt(w / 2, h / 2);
        Check(L"C 位移场：面板中心无位移", d.first == 0.0f && d.second == 0.0f,
              Fmt(0.0) + L"," + Fmt(0.0));
      }
      // 上边缘：向内 = +y（屏幕坐标向下为 +y）
      {
        const auto d = fieldAt(w / 2, panel.top);          // 像素中心 20.5 ⇒ 内侧 0.5px
        Check(L"C 位移场：上边缘向内（+y）", d.second > 10.0f && std::fabs(d.first) < 0.01f,
              L"dx=" + Fmt(d.first) + L" dy=" + Fmt(d.second));
      }
      // 左边缘：向内 = +x
      {
        const auto d = fieldAt(panel.left, h / 2);
        Check(L"C 位移场：左边缘向内（+x）", d.first > 10.0f && std::fabs(d.second) < 0.01f,
              L"dx=" + Fmt(d.first) + L" dy=" + Fmt(d.second));
      }
      // 左右对称
      {
        const auto l = fieldAt(panel.left, h / 2);
        const auto r = fieldAt(panel.right - 1, h / 2);
        Check(L"C 位移场：左右镜像对称", l.first > 0.0f && r.first < 0.0f &&
                                           std::fabs(l.first + r.first) < 0.5f,
              L"L=" + Fmt(l.first) + L" R=" + Fmt(r.first));
      }
      // 面板外：恒等（不含圆角外的四角）
      {
        const auto d = fieldAt(4, 4);
        Check(L"C 位移场：面板外无位移", d.first == 0.0f && d.second == 0.0f);
      }
      // 有效位移上限 = 0.5 × glassThickness（feDisplacementMap 的 scale×(C−0.5) 语义）
      {
        const float max1d = Displacement1D(0.0f, params);
        Check(L"C 标定：1D 最大位移 = glassThickness（库 scale=maxDisp，无 0.5）",
              std::fabs(max1d - params.glassThickness) < 2.0f, Fmt(max1d) + L"px");
        Check(L"C 位移场：像素最大位移不超过 glassThickness",
              f.maxDisp <= params.glassThickness + 1.0f, Fmt(f.maxDisp) + L"px");
      }
    }

    // 折射确实搬动了像素：左边缘应采到内侧（x≥45 的暗区）的内容
    std::vector<uint8_t> edge((size_t)w * h * 4, 255);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        uint8_t* q = edge.data() + ((size_t)y * w + x) * 4;
        const uint8_t v = (x < 45) ? 255 : 0;
        q[0] = q[1] = q[2] = v;
        q[3] = 255;
      }
    }
    std::vector<uint8_t> plain;
    ApplyRefraction(edge.data(), w, h, w * 4, f, 0.0f, &plain);
    const size_t ei = ((size_t)(h / 2) * (size_t)w + (size_t)panel.left) * 4;
    const size_t ci = ((size_t)(h / 2) * (size_t)w + (size_t)(w / 2)) * 4;
    Check(L"C 折射：边缘像素采到内侧内容（黑区被拉出）",
          plain.size() == edge.size() && plain[ei] < 128 && plain[ei + 1] < 128 &&
              plain[ei + 2] < 128,
          L"edgeRGB=" + std::to_wstring(plain[ei + 2]) + L"," + std::to_wstring(plain[ei + 1]) +
              L"," + std::to_wstring(plain[ei]));
    Check(L"C 折射：面板中心逐字节不变",
          plain.size() == edge.size() && std::memcmp(plain.data() + ci, edge.data() + ci, 4) == 0);

    // 2026-10-22：样板库没有色散（chroma=0）；保留"灰度输入 R=B"的等价性检查。
    Check(L"C 色散：chroma=0 时 R=B",
          plain.size() == edge.size() && plain[ei] == plain[ei + 2]);

    // 参数 / 几何自证：内缘位移为 0；非法几何直接失败（避免“夹具永远绿”）
    {
      Check(L"C 参数：1D 内缘位移为 0", Displacement1D(1.0f, params) == 0.0f);
      GlassField bad;
      const RECT empty{10, 10, 10, 10};
      Check(L"C 参数：空面板几何被拒绝", !BuildGlassField(32, 32, empty, 8.0f, params, &bad));
    }
  }

  // ---- ⑥ 社区模型（liquid-gl）宽折射带 ----
  {
    const int w = 220, h = 220;
    const RECT panel{20, 20, 200, 200};
    GlassField sf;
    const bool built = BuildGlassFieldSmooth(w, h, panel, 30.0f, &sf);
    Check(L"社区模型：位移场构建成功", built && sf.valid(), L"maxDisp=" + Fmt(sf.maxDisp));
    if (built && sf.valid()) {
      const auto at = [&](int x, int y) {
        const size_t i = (size_t)y * (size_t)w + (size_t)x;
        return std::pair<float, float>{sf.dx[i], sf.dy[i]};
      };
      const auto dTop = at(w / 2, panel.top);
      Check(L"社区模型：上边缘向内（+y）", dTop.second > 5.0f && std::fabs(dTop.first) < 0.01f,
            L"dy=" + Fmt(dTop.second));
      const auto dLeft = at(panel.left, h / 2);
      Check(L"社区模型：左边缘向内（+x）", dLeft.first > 5.0f && std::fabs(dLeft.second) < 0.01f,
            L"dx=" + Fmt(dLeft.first));
      // 宽折射带：在边缘内 10px 处，社区模型仍有明显位移；Snell 模型此时已接近 0
      GlassField snell;
      BuildGlassField(w, h, panel, 30.0f, params, &snell);
      const auto dWide = at(w / 2, panel.top + 10);
      const size_t wi = (size_t)(panel.top + 10) * (size_t)w + (size_t)(w / 2);
      const float snellAt = snell.valid() ? snell.dy[wi] : 0.0f;
      Check(L"社区模型：带宽明显宽于 Snell（内 10px 仍有位移）",
            dWide.second > 1.0f && dWide.second > snellAt + 0.5f,
            L"community=" + Fmt(dWide.second) + L"（Snell 场同点=" + Fmt(snellAt) + L"）");
      Check(L"社区模型：中心无位移",
            at(w / 2, h / 2).first == 0.0f && at(w / 2, h / 2).second == 0.0f);
      Check(L"社区模型：最大位移有界（≤0.09×minDim）", sf.maxDisp <= 0.09f * 180.0f + 1.0f,
            Fmt(sf.maxDisp));
    }
  }

  // ---- ⑥ 全链耗时（模糊 + 折射 + 饱和，C 段预算）----
  {
    const int w = 580, h = 492;
    std::vector<uint8_t> src;
    FillChecker(&src, w, h, 12);
    GlassField f;
    const bool built = BuildGlassField(w, h, RECT{18, 18, w - 18, h - 18}, 30.0f, params, &f);
    std::vector<double> ms;
    std::vector<uint8_t> dst;
    if (built) {
      for (int i = 0; i < 10; ++i) {
        const double t0 = NowMs();
        const bool ok = PrepareGlassBackdrop(src.data(), w, h, w * 4, f, params, &dst);
        const double dt = NowMs() - t0;
        if (!ok) break;
        ms.push_back(dt);
      }
    }
    std::sort(ms.begin(), ms.end());
    const double p50 = ms.empty() ? 1e9 : ms[ms.size() / 2];
    wchar_t buf[200]{};
    _snwprintf_s(buf, _TRUNCATE, L"     %dx%d: p50=%.2fms（blur+refraction+saturate，折射场已预计算）",
                 w, h, p50);
    g_table += buf;
    g_table += L"\n";
    const double limit = injectBreak ? 0.0 : 16.7;
    Check(L"C 耗时：580×492 全链 p50 ≤ 16.7ms", p50 <= limit, Fmt(p50) + L" ms");

    // 社区模型（若将来启用）也要进同一预算
    GlassField sf;
    if (BuildGlassFieldSmooth(w, h, RECT{18, 18, w - 18, h - 18}, 30.0f, &sf)) {
      std::vector<double> ms2;
      std::vector<uint8_t> dst2;
      for (int i = 0; i < 8; ++i) {
        const double t0 = NowMs();
        const bool ok = PrepareGlassBackdrop(src.data(), w, h, w * 4, sf, params, &dst2);
        const double dt = NowMs() - t0;
        if (!ok) break;
        ms2.push_back(dt);
      }
      std::sort(ms2.begin(), ms2.end());
      const double p2 = ms2.empty() ? 1e9 : ms2[ms2.size() / 2];
      Check(L"C 耗时：社区模型 580×492 全链 p50 ≤ 16.7ms", p2 <= limit, Fmt(p2) + L" ms");
    } else {
      Check(L"C 耗时：社区模型 580×492 全链 p50 ≤ 16.7ms", false, L"场构建失败");
    }
  }

  // ---- ⑦ 设置滑块的唯一换算点（settings.glassStrength 0–1 → n / bezel）----
  {
    const GlassParams s0 = GlassParamsForStrength(0.0);
    const GlassParams s5 = GlassParamsForStrength(0.5);
    const GlassParams s10 = GlassParamsForStrength(1.0);
    const GlassParams over = GlassParamsForStrength(2.0);
    // 2026-10-22：与样板 PRESETS 对齐 —— 0 = soft（1.42/14），1 = strong（1.78/26）。
    Check(L"强度映射：0 → n=1.42 / bezel=14",
          std::fabs(s0.refractiveIndex - 1.42f) < 1e-4f && std::fabs(s0.bezelDip - 14.0f) < 1e-4f,
          L"n=" + Fmt(s0.refractiveIndex, 3) + L" bezel=" + Fmt(s0.bezelDip, 1));
    Check(L"强度映射：0.5 → n=1.60 / bezel=20",
          std::fabs(s5.refractiveIndex - 1.60f) < 1e-4f && std::fabs(s5.bezelDip - 20.0f) < 1e-4f,
          L"n=" + Fmt(s5.refractiveIndex, 3) + L" bezel=" + Fmt(s5.bezelDip, 1));
    Check(L"强度映射：1 → n=1.78 / bezel=26",
          std::fabs(s10.refractiveIndex - 1.78f) < 1e-4f &&
              std::fabs(s10.bezelDip - 26.0f) < 1e-4f,
          L"n=" + Fmt(s10.refractiveIndex, 3) + L" bezel=" + Fmt(s10.bezelDip, 1));
    Check(L"强度映射：越界收窄（2 → 1）", std::fabs(over.refractiveIndex - 1.78f) < 1e-4f);
  }

  g_table += L"\n# 汇总: checks=" + std::to_wstring(g_checks) + L" fail=" +
             std::to_wstring(g_bad) + L"\n";
  WriteReport(dir, L"B7a2-test-material.md", g_table);
  Log::Info(L"test-material 结束: checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

}  // namespace mf
