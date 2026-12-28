// MacFolder · probe/ProbeGlassSnapshot.cpp
// D77（2026-10-25）：**桌面宿主快照背板的视觉 A/B 探针**。
//
// 要回答的问题只有一个：把「壁纸+图标」的宿主快照当背板喂给 ComposeGlass 之后，
// 玻璃到底长什么样？——这是 D74（不读屏、不设 WDA）约束下唯一能拿到的背景源。
//
// 输出四张图（同一块面板、同一位置）：
//   01-desktop-raw.png     面板背后的真实桌面（未模糊）      ← 参照
//   02-backdrop-blur.png   喂给玻璃的那张背板（σ + 饱和）   ← 中间态
//   03-glass-onscreen.png  玻璃贴图按 ULW 规则压到桌面上     ← **有背板的上屏形态**
//   04-noglass-onscreen.png 同上，但不给背板（hasBg=false）  ← **当前的 D74 形态**
//
// 判定（机器可判 + 落盘供人眼）：
//   ① 背板非黑（宿主快照真的拿到了壁纸）；
//   ② 有/无背板两帧的中心亮度差 > 8（证明背板真的进到了着色器，而不是"参数摆设"）；
//   ③ 边缘带存在 RGB 分离（色散真的在跑）；
//   ④ 记录中心/边缘/带外的 alpha 与亮度，供回归对比。
// 退出码 0 = ①②③ 全过；2 = 任一失败。

#include "probe/Probes.h"
#include "probe/ShotCapture.h"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "common/Dpi.h"
#include "common/Log.h"
#include "ui/DesktopBackdrop.h"
#include "ui/GlassShader.h"
#include "ui/Theme.h"
#include "ui/Renderer.h"
#include "config/ConfigStore.h"

namespace mf {
namespace {

// 用同一份宿主壁纸比较有字和只留投影的同位像素。黑白控制帧筛选字芯，
// 避免把抗锯齿边沿当成笔画。仅作当前壁纸诊断，不改变 GS-03 的负向证明。
void MeasureInk(std::ostream& report, const DesktopBackdropResult& raw,
                const DesktopBackdropResult& bd, RECT screen, UINT dpi) {
  Renderer renderer;
  if (!renderer.Init()) { report << "contrast unavailable: renderer\n"; return; }
  const LONG x = (screen.left + screen.right) / 2, y = (screen.top + screen.bottom) / 2;
  const LONG half = MulDiv(48, dpi, 96);
  for (bool empty : {false, true}) for (bool dark : {true, false}) {
    LayoutInput li;
    li.anchor = {x-half, y-half, x+half, y+half};
    li.workArea = screen;
    li.dpi = dpi;
    li.grid = {3,3};
    li.itemCount = empty ? 0 : 9;
    RenderInput in;
    in.layout = LayoutEngine::Compute(li);
    in.dpi = dpi;
    in.contentDark = dark;
    const Settings defaults;
    in.glassStyle = RenderInput::GlassStyle::Sample;
    in.glassOpacity = (float)defaults.glassOpacity;
    in.veilStrength = (float)defaults.veilStrength;
    in.glassStrength = (float)defaults.glassStrength;
    in.backdropBlur = (float)defaults.backdropBlur;
    in.backdrop.bgra = bd.bgra.data();
    in.backdrop.screenRect = bd.screenRect;
    in.backdrop.w = bd.w;
    in.backdrop.h = bd.h;
    in.backdrop.stride = bd.w * 4;
    in.backdropSeq = 1;
    in.items.resize(li.itemCount);
    for (auto& item : in.items) item.name = L"应用程序";
    using Ink = RenderInput::InkProbe;
    RenderSurface normal, bg, white, black;
    auto draw = [&](Ink ink, RenderSurface& out) {
      in.inkProbe = ink;
      return in.layout.ok && renderer.Render(in, &out) &&
             out.w == normal.w && out.h == normal.h;
    };
    report << "contrast " << (empty ? "empty" : "name") << (dark ? " dark" : " light");
    if (!draw(Ink::Normal, normal) || !draw(Ink::Hidden, bg) ||
        !draw(Ink::White, white) || !draw(Ink::Black, black)) {
      report << " unavailable\n";
      continue;
    }
    std::vector<double> ratios;
    const auto& rect = raw.screenRect;
    for (int j=0; j<normal.h; ++j) for (int i=0; i<normal.w; ++i) {
      const size_t k = ((size_t)j * normal.w + i) * 4;
      if ((int)white.bgra[k+1] - black.bgra[k+1] < 230) continue;
      const LONG u = in.layout.widget.left + i - rect.left;
      const LONG v = in.layout.widget.top + j - rect.top;
      if (u < 0 || u >= rect.right-rect.left || v < 0 || v >= rect.bottom-rect.top) continue;
      const size_t b = ((size_t)(v*raw.h/(rect.bottom-rect.top))*raw.w +
                        u*raw.w/(rect.right-rect.left))*4;
      auto luminance = [&](const RenderSurface& f) {
        auto linear = [&](int c) {
          const double t = std::min(1., (f.bgra[k+c] + raw.bgra[b+c]*(1.-f.bgra[k+3]/255.))/255.);
          return t <= .04045 ? t/12.92 : std::pow((t+.055)/1.055,2.4);
        };
        return .2126*linear(2)+.7152*linear(1)+.0722*linear(0)+.05;
      };
      const double a = luminance(normal), base = luminance(bg);
      ratios.push_back(std::max(a,base)/std::min(a,base));
    }
    std::sort(ratios.begin(), ratios.end());
    report << " pixels=" << ratios.size();
    if (!ratios.empty()) report << " p10=" << ratios[ratios.size()/10]
                                << " median=" << ratios[ratios.size()/2];
    report << "\n";
  }
}

struct Img {
  std::vector<uint8_t> bgra;   // 不透明
  int w = 0, h = 0;
};

// 预乘玻璃压到不透明底图上：out = glass + dst·(1−a)（与 ULW/DWM 的合成同式）
void CompositeOver(const std::vector<uint8_t>& glassPremul, std::vector<uint8_t>* dst) {
  if (!dst || dst->size() != glassPremul.size()) return;
  for (size_t i = 0; i + 3 < dst->size(); i += 4) {
    const int a = glassPremul[i + 3];
    const int keep = 255 - a;
    for (int c = 0; c < 3; ++c) {
      const int v = glassPremul[i + c] + ((*dst)[i + c] * keep + 127) / 255;
      (*dst)[i + c] = (uint8_t)std::min(255, v);
    }
    (*dst)[i + 3] = 255;
  }
}

double Luma(const uint8_t* p) { return 0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0]; }

// 在玻璃贴图里取某点（局部坐标）的亮度 / alpha
struct Sample {
  double lum = 0.0;
  int a = 0;
};
Sample At(const std::vector<uint8_t>& bgra, int w, int x, int y) {
  const uint8_t* p = bgra.data() + ((size_t)y * (size_t)w + (size_t)x) * 4;
  Sample s;
  s.a = p[3];
  if (s.a > 0) {
    // 预乘 → 直通，才能与底图亮度比较
    const double inv = 255.0 / (double)s.a;
    uint8_t c[4] = {(uint8_t)std::min(255.0, p[0] * inv), (uint8_t)std::min(255.0, p[1] * inv),
                    (uint8_t)std::min(255.0, p[2] * inv), 255};
    s.lum = Luma(c);
  }
  return s;
}

bool SavePng(const std::vector<uint8_t>& bgra, int w, int h, const std::wstring& path) {
  std::wstring err;
  const bool ok = WriteBgraToPng(bgra, w, h, path, &err);
  if (!ok) Log::Warn(L"glass-snapshot: 落盘失败 " + path + L" " + err);
  return ok;
}

}  // namespace

int RunProbeGlassSnapshot(const std::wstring& outDir, bool injectBreak) {
  const std::wstring dir = outDir.empty() ? L"glass-snapshot-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);

  // 门禁报告（run-gate.ps1 按 `checks=N fail=M` 统计，与其它门禁同一格式）
  std::ofstream report((dir + L"\\glass-snapshot-report.txt").c_str(),
                       std::ios::binary | std::ios::trunc);
  int checks = 0, fails = 0;
  auto Report = [&](bool ok, const std::wstring& name, const std::wstring& detail) {
    ++checks;
    if (!ok) ++fails;
    const std::wstring line = std::wstring(ok ? L"OK   " : L"FAIL ") + name + L"  " + detail;
    Log::Info(L"glass-snapshot: " + line);
    if (report.is_open()) {
      report << Narrow(line) << "\n";
    }
  };

  // ---- 画布：主屏中心放一块 520×520 的玻璃（面板越大，折射带越容易看出来）----
  RECT mon{0, 0, 1920, 1200};
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hm, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY)) {
          *reinterpret_cast<RECT*>(lp) = mi.rcMonitor;
          return FALSE;
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&mon));
  const int dpi = (int)SystemDpi();
  const float scale = (float)dpi / 96.0f;
  const int side = (int)std::lround(520.0 * scale);
  RECT panel;
  panel.left = mon.left + ((mon.right - mon.left) - side) / 2;
  panel.top = mon.top + ((mon.bottom - mon.top) - side) / 2;
  panel.right = panel.left + side;
  panel.bottom = panel.top + side;

  Log::Info(L"glass-snapshot: 面板 " + std::to_wstring(side) + L"px dpi=" + std::to_wstring(dpi) +
            L" rect=" + std::to_wstring(panel.left) + L"," + std::to_wstring(panel.top));

  const theme::GlassLook look = theme::LookForStrengthAndBlur(0.5f, 0.6f);
  RECT want = panel;
  {
    const int margin = (int)std::lround(18.0f * scale);
    want.left -= margin;
    want.top -= margin;
    want.right += margin;
    want.bottom += margin;
  }

  // ---- 1) 真实桌面（σ=0，不模糊）：既是参照图，也是"上屏时的底" ----
  DesktopBackdropResult raw;
  std::wstring err;
  if (!BuildDesktopBackdrop(want, 0.0f, 1.0f, dpi, &raw, &err)) {
    Log::Error(L"glass-snapshot: 桌面快照失败 " + err);
    return 2;
  }
  Img rawImg;
  rawImg.bgra = raw.bgra;
  rawImg.w = raw.w;
  rawImg.h = raw.h;
  SavePng(rawImg.bgra, rawImg.w, rawImg.h, dir + L"\\01-desktop-raw.png");

  // ---- 2) 喂给玻璃的背板（σ + 饱和）----
  DesktopBackdropResult bd;
  if (!BuildDesktopBackdrop(want, look.frost.blurSigmaDip, look.frost.saturate, dpi, &bd, &err)) {
    Log::Error(L"glass-snapshot: 模糊背板失败 " + err);
    return 2;
  }
  SavePng(bd.bgra, bd.w, bd.h, dir + L"\\02-backdrop-blur.png");

  // ---- 3) 合成：有背板 / 无背板 ----
  PlateSpec spec;
  spec.w = panel.right - panel.left;
  spec.h = panel.bottom - panel.top;
  spec.panelScreen = panel;
  spec.radiusPx = look.geo.panelRadiusDip * scale;
  spec.scale = scale;
  spec.look = look;
  spec.opacity = 0.85f;   // 与 Renderer::kGlassBodyOpacity 同口径

  auto backdropOf = [](const DesktopBackdropResult& src) {
    BackdropView bv;
    bv.bgra = src.bgra.data();
    bv.w = src.w;
    bv.h = src.h;
    bv.stride = src.w * 4;
    bv.screenRect = src.screenRect;
    return bv;
  };
  const BackdropView bv = backdropOf(bd);
  const BackdropView none;

  std::vector<uint8_t> withGlass, noGlass;
  if (!ComposeGlass(bv, spec, &withGlass)) {
    Log::Error(L"glass-snapshot: ComposeGlass(有背板) 失败");
    return 2;
  }
  if (!ComposeGlass(none, spec, &noGlass)) {
    Log::Error(L"glass-snapshot: ComposeGlass(无背板) 失败");
    return 2;
  }

  // 玻璃贴图尺寸 = 面板尺寸；压到桌面对应区域上（桌图原点 = want 左上）
  auto screenOf = [&](const std::vector<uint8_t>& glass, const wchar_t* name) {
    Img out;
    out.w = spec.w;
    out.h = spec.h;
    out.bgra.assign((size_t)spec.w * (size_t)spec.h * 4, 0);
    const int rw = raw.screenRect.right - raw.screenRect.left;
    const int rh = raw.screenRect.bottom - raw.screenRect.top;
    for (int y = 0; y < spec.h; ++y) {
      const int sy = std::clamp<int>((panel.top + y - raw.screenRect.top) * raw.h / rh, 0, raw.h - 1);
      for (int x = 0; x < spec.w; ++x) {
        const int sx = std::clamp<int>((panel.left + x - raw.screenRect.left) * raw.w / rw, 0, raw.w - 1);
        std::memcpy(out.bgra.data() + ((size_t)y * spec.w + x) * 4,
                    raw.bgra.data() + ((size_t)sy * raw.w + sx) * 4, 4);
      }
    }
    CompositeOver(glass, &out.bgra);
    SavePng(out.bgra, out.w, out.h, dir + L"\\" + name);
    return out;
  };
  const Img onBg = screenOf(withGlass, L"03-glass-onscreen.png");
  const Img noBg = screenOf(noGlass, L"04-noglass-onscreen.png");

  // ---- 3.5) 模糊档位对比：同一块面板，b = 0.15 / 0.35 / 0.60 ----
  //   为什么要这一组：σ 太大时背景被糊平，**折射带没有内容可掰**（看起来只是毛玻璃）；
  //   σ 小一点，位移带才会在强边上显出"被掰弯"的形变。iOS 26 的观感正是"看得清 + 边缘弯"。
  for (float b : {0.15f, 0.35f, 0.60f}) {
    const theme::GlassLook lk = theme::LookForStrengthAndBlur(0.5f, b);
    DesktopBackdropResult bdN;
    if (!BuildDesktopBackdrop(want, lk.frost.blurSigmaDip, lk.frost.saturate, dpi, &bdN, &err)) {
      Log::Warn(L"glass-snapshot: 档位 b=" + std::to_wstring(b) + L" 背板失败");
      continue;
    }
    PlateSpec sp = spec;
    sp.look = lk;
    std::vector<uint8_t> g;
    BackdropView bvN = backdropOf(bdN);
    if (!ComposeGlass(bvN, sp, &g)) continue;
    Img on = screenOf(g, (L"05-glass-b" + std::to_wstring((int)(b * 100)) + L".png").c_str());
    (void)on;
  }

  // ---- 3.5b) "背板进了着色器"同样不能拿真实桌面当判据（2026-10-30 · A3 同族）----
  //   实测：真实桌面下中心亮度差 Δ=4（阈值 8），而同一二进制前一小时是 OK ——
  //   因为 Δ 取决于"壁纸中心亮度"与"玻璃自身底色"的相对关系 ⇒ 换壁纸就翻转。
  //   改用纯灰(160)合成背板：无背板玻璃中心是深色 tint + 白纱，有背板时会被抬到 ~160，
  //   Δ 稳定且量级大；真实桌面的 Δ 只作诊断打印。
  DesktopBackdropResult flat;
  flat.w = spec.w;
  flat.h = spec.h;
  flat.screenRect = panel;
  flat.bgra.assign((size_t)spec.w * (size_t)spec.h * 4, 0);
  for (size_t i = 0; i + 3 < flat.bgra.size(); i += 4) {
    flat.bgra[i + 0] = 160;
    flat.bgra[i + 1] = 160;
    flat.bgra[i + 2] = 160;
    flat.bgra[i + 3] = 255;
  }
  const int midX = spec.w / 2, midY = spec.h / 2;
  double lumFlat = 0.0, lumBare = 0.0;
  {
    std::vector<uint8_t> g;
    if (ComposeGlass(backdropOf(flat), spec, &g)) {
      lumFlat = Luma(g.data() + ((size_t)midY * (size_t)spec.w + midX) * 4);
    }
    lumBare = Luma(noGlass.data() + ((size_t)midY * (size_t)spec.w + midX) * 4);
  }

  // ---- 3.6) 色散判据：改用**合成棋盘背板**（2026-10-30 · A3）------------------
  //   实测（2026-10-30）：真实桌面背板下 max|R−B| = 1，而**无背板对照组也是 1**
  //   ⇒ 原判据 `maxChromaWith > 4` 在这台机器上没有任何区分力，且随时可能红/绿互换。
  //   算式：色散位移 = peakDisp(≈12.5 DIP) × chroma(≈0.045) ≈ **0.56px** —— 亚像素。
  //   在平滑壁纸上双线性采样几乎无差，只有壁纸恰好有强边才可能 >4 ⇒ 原判据实际测的是
  //   "壁纸有没有边"，不是"色散是否在跑"（KI-256）。
  //   合成 16px 黑白棋盘：硬边 + 双线性插值 ⇒ 0.56px 位移必然产生 ~140 的通道差，
  //   与桌面内容彻底解耦；阈值取 8，仍能抓住"色散整段没跑"的真回归。
  DesktopBackdropResult synth;
  synth.w = spec.w;
  synth.h = spec.h;
  synth.screenRect = panel;   // 与 spec.panelScreen 完全重合 ⇒ bscale = 1，位移即像素
  synth.bgra.assign((size_t)spec.w * (size_t)spec.h * 4, 0);
  for (int y = 0; y < spec.h; ++y) {
    for (int x = 0; x < spec.w; ++x) {
      const uint8_t v = ((((x / 16) + (y / 16)) & 1) != 0) ? 255 : 0;
      const size_t i = ((size_t)y * (size_t)spec.w + (size_t)x) * 4;
      synth.bgra[i + 0] = v;
      synth.bgra[i + 1] = v;
      synth.bgra[i + 2] = v;
      synth.bgra[i + 3] = 255;
    }
  }
  bool bareUnchanged = false;
  int synthChroma = 0;
  {
    const int bandS = (int)std::lround(14.0 * scale);
    std::vector<uint8_t> g;
    auto neutral = spec;
    neutral.look.lens.chroma = 0.0f;
    const auto sv = backdropOf(synth);
    std::vector<uint8_t> reference, bare;
    if (!ComposeGlass(sv, neutral, &reference) || !ComposeGlass(none, neutral, &bare) ||
        !ComposeGlass(sv, injectBreak ? neutral : spec, &g)) return 2;
    bareUnchanged = bare == noGlass;
    {
      for (int y = 0; y < spec.h; ++y) {
        for (int x = 0; x < spec.w; ++x) {
          const int d = std::min({x, y, spec.w - 1 - x, spec.h - 1 - y});
          if (d < 2 || d > bandS) continue;
          const size_t i = ((size_t)y * (size_t)spec.w + (size_t)x) * 4;
          synthChroma = std::max(synthChroma, std::abs((int)g[i + 2] - g[i] - ((int)reference[i + 2] - reference[i])));
        }
      }
    }
  }

  // ---- 4) 判定 ----
  size_t nonBlack = 0;
  for (size_t i = 0; i + 3 < bd.bgra.size(); i += 4) {
    if ((int)bd.bgra[i] + bd.bgra[i + 1] + bd.bgra[i + 2] > 24) ++nonBlack;
  }
  const double nbRatio = bd.bgra.empty() ? 0.0 : (double)nonBlack / (double)(bd.bgra.size() / 4);

  const int cx = spec.w / 2, cy = spec.h / 2;
  const double lumWith = Luma(onBg.bgra.data() + ((size_t)cy * (size_t)spec.w + cx) * 4);
  const double lumNo = Luma(noBg.bgra.data() + ((size_t)cy * (size_t)spec.w + cx) * 4);

  // 色散：位移带内（距边 2–10px）逐点最大 |R−B|（含天空高光，仅诊断）
  int maxChromaWith = 0, maxChromaNo = 0;
  const int band = (int)std::lround(14.0 * scale);
  for (int y = 0; y < spec.h; ++y) {
    for (int x = 0; x < spec.w; ++x) {
      const int d = std::min({x, y, spec.w - 1 - x, spec.h - 1 - y});
      if (d < 2 || d > band) continue;
      const size_t i = ((size_t)y * (size_t)spec.w + (size_t)x) * 4;
      maxChromaWith = std::max(maxChromaWith, std::abs((int)withGlass[i + 2] - (int)withGlass[i]));
      maxChromaNo = std::max(maxChromaNo, std::abs((int)noGlass[i + 2] - (int)noGlass[i]));
    }
  }

  const Sample cWith = At(withGlass, spec.w, cx, cy);
  const Sample cNo = At(noGlass, spec.w, cx, cy);

  Log::Info(L"glass-snapshot: 背板非黑 " + std::to_wstring((int)(nbRatio * 1000)) + L"/1000 host=" +
            bd.hostKind + L" 尺寸=" + std::to_wstring(bd.w) + L"x" + std::to_wstring(bd.h));
  Log::Info(L"glass-snapshot: 中心亮度 有背板=" + std::to_wstring((int)lumWith) +
            L" 无背板=" + std::to_wstring((int)lumNo) + L" 中心alpha 有=" +
            std::to_wstring(cWith.a) + L" 无=" + std::to_wstring(cNo.a));
  Log::Info(L"glass-snapshot: 边缘带色散 max|R-B| 有背板=" + std::to_wstring(maxChromaWith) +
            L" 无背板=" + std::to_wstring(maxChromaNo));

  Report(nbRatio > 0.10, L"背板非黑（宿主快照拿到了壁纸）",
         std::to_wstring((int)(nbRatio * 1000)) + L"/1000");
  Report(std::abs(lumFlat - lumBare) > 8.0,
         L"背板真的进了着色器（合成灰背板，中心亮度必须变）",
         L"合成灰=" + std::to_wstring((int)lumFlat) + L" 无背板=" +
             std::to_wstring((int)lumBare) + L" | 真实桌面Δ=" +
             std::to_wstring((int)std::abs(lumWith - lumNo)) + L"（诊断）");
  Report(synthChroma > 8, L"[GS-03] 棋盘边缘色散 |Δ(R−B)| > 8",
         L"合成=" + std::to_wstring(synthChroma) + L" 真实桌面=" +
             std::to_wstring(maxChromaWith) + L"（真实桌面值只作诊断，不作判据）");
  Report(bareUnchanged, L"[GS-04] 无背板时开关色散应逐像素一致", L"");

  if (report.is_open()) {
    if (!injectBreak) MeasureInk(report, raw, bd, mon, dpi);
    report << "checks=" << checks << " fail=" << fails << "\n";
    report.close();
  }
  // ---- 6) 不透明度阶梯（2026-10-27）：检查"双影" ----
  //   有背板时 alpha = glassOpacity ⇒ 屏幕 = o·模糊层 + (1−o)·锐利桌面。
  //   o 越低，锐利桌面占比越大 ⇒ 边缘出现"清晰细节叠在糊背景上"的重影感。
  //   用**梯度能量**量化：糊图低、原图高、混合介于两者之间。
  {
    auto gradEnergy = [](const std::vector<uint8_t>& bg, int w, int h) {
      double sum = 0.0;
      int n = 0;
      for (int y = 1; y < h; ++y) {
        for (int x = 1; x < w; ++x) {
          const size_t i = ((size_t)y * (size_t)w + (size_t)x) * 4;
          const size_t i2 = i - 4;
          const double a = 0.2126 * bg[i + 2] + 0.7152 * bg[i + 1] + 0.0722 * bg[i];
          const double b2 = 0.2126 * bg[i2 + 2] + 0.7152 * bg[i2 + 1] + 0.0722 * bg[i2];
          sum += std::fabs(a - b2);
          ++n;
        }
      }
      return n ? sum / n : 0.0;
    };
    const double gRaw = gradEnergy(raw.bgra, raw.w, raw.h);
    const double gBlur = gradEnergy(bd.bgra, bd.w, bd.h);
    Log::Info(L"glass-snapshot: 梯度能量 原图=" + std::to_wstring((int)(gRaw * 10)) +
              L"/10 模糊层=" + std::to_wstring((int)(gBlur * 10)) + L"/10");
    for (float o : {1.0f, 0.85f, 0.68f}) {
      PlateSpec sp = spec;
      sp.opacity = o;
      std::vector<uint8_t> g;
      if (!ComposeGlass(backdropOf(bd), sp, &g)) continue;
      const std::wstring name = L"08-onscreen-o" + std::to_wstring((int)(o * 100)) + L".png";
      Img on = screenOf(g, name.c_str());
      Log::Info(L"glass-snapshot: o=" + std::to_wstring((int)(o * 100)) + L" 梯度能量=" +
                std::to_wstring((int)(gradEnergy(on.bgra, on.w, on.h) * 10)) + L"/10 → " + name);
    }
  }

  Log::Info(L"glass-snapshot: 输出=" + dir + L" checks=" + std::to_wstring(checks) +
            L" fail=" + std::to_wstring(fails));
  const int rc = fails ? 2 : 0;

  // ---- 5) 附加核对：挂件真实位置（左上角）背后的桌面到底有什么 ----
  //   为什么单列：`--dump-widget` 的实拍里玻璃背景是一块平滑渐变，看不出桌面图标，
  //   要么"那里本来就平"、要么"模糊把图标吃掉了"。把该位置的**原图**也落一张，才能归因。
  {
    const int wpx = (int)std::lround(275.0 * scale);
    const int hpx = (int)std::lround(275.0 * scale);
    RECT wr{mon.left + 5, mon.top + 29, mon.left + 5 + wpx, mon.top + 29 + hpx};
    RECT want2{wr.left - 22, wr.top - 22, wr.right + 22, wr.bottom + 22};
    DesktopBackdropResult raw2, bd2;
    if (BuildDesktopBackdrop(want2, 0.0f, 1.0f, dpi, &raw2, &err) &&
        BuildDesktopBackdrop(want2, look.frost.blurSigmaDip, look.frost.saturate, dpi, &bd2, &err)) {
      SavePng(raw2.bgra, raw2.w, raw2.h, dir + L"\\06-widget-pos-raw.png");
      SavePng(bd2.bgra, bd2.w, bd2.h, dir + L"\\07-widget-pos-blur.png");
      Log::Info(L"glass-snapshot: 挂件位置原图 " + std::to_wstring(raw2.w) + L"x" +
                std::to_wstring(raw2.h) + L" 已落盘（06/07）");
    }
  }

  return rc;
}

}  // namespace mf
