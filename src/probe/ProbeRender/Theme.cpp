#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"
#include "ui/GlassShader.h"
#include "ui/Material.h"
#include "ui/Theme.h"
#include <algorithm>

namespace mf::probe::render {
void Cases::Theme() {
  // ---- B7a-2 背板（合成输入；不抓屏）----
  //   判据：① 容器中心从"深色 tint"变成"品红 tint"；② 四角仍透明（圆角裁剪生效）；
  //   ③ 不给背板时与旧行为一致（中心仍是深色）。用**纯色合成图**，避免依赖真实桌面。
  // ---- iOS 26（2026-10-22）：玻璃对背景明暗的自适应 ----
  //   用户上报「玻璃效果在暗处变黑」。根因有两条，都有断言守：
  //     ① 抓帧侧 HDR 线性值没做 linear→sRGB ⇒ 暗部塌黑（`--test-capture` 的四条解码断言）；
  //     ② 材质侧原先只做**单向**压暗 ⇒ 暗色壁纸下玻璃=黑，面板失去边界（本节）。
  //   这里用纯色合成背板直接测 GlassShader，不需要窗口/桌面。
  gate.Row(L"\n## iOS 26 玻璃：背景明暗自适应");
  {
    const theme::GlassLook look = theme::DefaultLook();
    auto centerLuma = [&](int v) -> double {
      const int W = 120, H = 120;
      std::vector<uint8_t> bg((size_t)W * (size_t)H * 4, 0);
      for (size_t i = 0; i < bg.size(); i += 4) {
        bg[i + 0] = bg[i + 1] = bg[i + 2] = (uint8_t)v;
        bg[i + 3] = 255;
      }
      BackdropView bv;
      bv.bgra = bg.data();
      bv.w = W;
      bv.h = H;
      bv.stride = W * 4;
      bv.screenRect = RECT{0, 0, W, H};
      PlateSpec spec;
      spec.w = W;
      spec.h = H;
      spec.panelScreen = RECT{0, 0, W, H};
      spec.radiusPx = 24.0f;
      spec.scale = 1.0f;
      spec.look = look;
      std::vector<uint8_t> out;
      if (!ComposeGlass(bv, spec, &out) || out.size() < bg.size()) return -1.0;
      const uint8_t* p = out.data() + ((size_t)(H / 2) * (size_t)W + (size_t)(W / 2)) * 4;
      return 0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0];
    };
    const double dark = centerLuma(18);     // 近黑壁纸
    const double bright = centerLuma(235);  // 亮壁纸
    // ---- D77h（2026-10-27）：改成**双向**窗口 ----
    //   原判据只有下界 60（防"塌成黑"），那是 D74 时代的产物：当时 `hasBg` 恒假、
    //   明暗自适应整段不执行，没人见过它真跑起来的样子。
    //   D77 之后它真的在跑，实测 **背景 18 ⇒ 玻璃 79（4.4 倍）** = 发光的板，
    //   与用户「深色下太亮、不通透」的裁决冲突 ⇒ 抬升上限从 0.22 降到 0.10（令牌
    //   `Frost::darkLiftGain`），暗背景玻璃落到 ~53（2.9 倍）。
    //   阈值改窗口：>38 防塌黑（关掉抬升是 42，留 4 的余量）、<70 防"发光"。
    gate.Check(L"暗背景：玻璃不许塌成黑、也不许发光（38 < lum < 70）", dark > 38.0 && dark < 70.0,
          L"lum=" + std::to_wstring((int)dark) +
              L"（背景 18；关掉抬升=42，旧值 0.22 时=79 ⇒ 上界 70 能抓住「发光」回归）");
    gate.Check(L"亮背景：玻璃必须比背景压暗（保白字可读）", bright < 235.0 * 0.92,
          L"lum=" + std::to_wstring((int)bright) + L"（背景 235）");
    gate.Check(L"明暗自适应方向正确（暗处抬升、亮处压暗）", dark > 38.0 && bright < 216.0,
          L"dark=" + std::to_wstring((int)dark) + L" bright=" + std::to_wstring((int)bright));

    // ---- 2026-12-29 晶莹水晶玻璃与色彩解析回归 ----
    auto centerRgb = [&](uint8_t rIn, uint8_t gIn, uint8_t bIn, uint8_t outRgb[3]) -> bool {
      const int W = 120, H = 120;
      std::vector<uint8_t> bg((size_t)W * (size_t)H * 4, 0);
      for (size_t i = 0; i < bg.size(); i += 4) {
        bg[i + 0] = bIn;
        bg[i + 1] = gIn;
        bg[i + 2] = rIn;
        bg[i + 3] = 255;
      }
      BackdropView bv;
      bv.bgra = bg.data();
      bv.w = W;
      bv.h = H;
      bv.stride = W * 4;
      bv.screenRect = RECT{0, 0, W, H};
      PlateSpec spec;
      spec.w = W;
      spec.h = H;
      spec.panelScreen = RECT{0, 0, W, H};
      spec.radiusPx = 24.0f;
      spec.scale = 1.0f;
      spec.look = look;
      std::vector<uint8_t> out;
      if (!ComposeGlass(bv, spec, &out) || out.size() < bg.size()) return false;
      const uint8_t* p = out.data() + ((size_t)(H / 2) * (size_t)W + (size_t)(W / 2)) * 4;
      outRgb[0] = p[2];
      outRgb[1] = p[1];
      outRgb[2] = p[0];
      return true;
    };
    uint8_t midRgb[3]{};
    const bool okMid = centerRgb(160, 160, 160, midRgb);
    const int brDiff = std::abs((int)midRgb[2] - (int)midRgb[0]);
    const int grDiff = std::abs((int)midRgb[1] - (int)midRgb[0]);
    gate.Check(L"晶莹玻璃色彩：中性灰 160 无冷蓝偏色（|B-R|≤4 且 |G-R|≤4）",
               okMid && brDiff <= 4 && grDiff <= 4,
               L"rgb=(" + std::to_wstring(midRgb[0]) + L"," + std::to_wstring(midRgb[1]) + L"," +
                   std::to_wstring(midRgb[2]) + L")");
    gate.Check(L"晶莹玻璃通透度：亮背景 235 保持高通透明亮（175 < lum < 216）",
               bright > 175.0 && bright < 216.0,
               L"lum=" + std::to_wstring((int)bright));
    uint8_t warmRgb[3]{};
    const bool okWarm = centerRgb(240, 170, 90, warmRgb);
    gate.Check(L"晶莹玻璃暖色保真：暖琥珀保持 R>G>B 且 R-B>90",
               okWarm && warmRgb[0] > warmRgb[1] && warmRgb[1] > warmRgb[2] &&
                   ((int)warmRgb[0] - (int)warmRgb[2]) > 90,
               L"rgb=(" + std::to_wstring(warmRgb[0]) + L"," + std::to_wstring(warmRgb[1]) + L"," +
                   std::to_wstring(warmRgb[2]) + L")");
  }

  // ================= B7b-1：主题（浅 / 深）=================
  //   为什么必须有**像素级**断言：`settings.theme` 在 B6b 交付时是"写而不读"（面板上明写着待 B7b）。
  //   本轮接上后，只断言"函数返回了两套颜色"是不够的 —— 那种断言在"渲染器根本没读它"时照样全绿
  //   （KI-102 同族的坑：夹具与被测对象分叉）。所以这里翻的是 `RenderInput::contentDark`，
  //   量的是**出图后的名称带**。
  //   判据（双向，全部用相对量，不依赖玻璃底色绝对值）：
  //     ① 只翻 contentDark ⇒ 画面必须变化（≥200 像素）；
  //     ② 名称带里"亮到发白"的像素：深色档必须显著多于浅色档（白字）；
  //     ③ 名称带里"暗到发黑"的像素：浅色档必须显著多于深色档（深字）。
  gate.Row(L"\n## B7b-1 主题：浅色档用深字");
  {
    auto lumOf = [](const theme::Rgba& c) { return 0.114f * c.b + 0.587f * c.g + 0.299f * c.r; };
    const theme::Content darkC = theme::ContentFor(true);
    const theme::Content lightC = theme::ContentFor(false);
    gate.Check(L"B7b-1 ContentFor(true) 名称色为亮（lum > 0.80）", lumOf(darkC.nameText) > 0.80f,
          L"lum=" + std::to_wstring((int)(lumOf(darkC.nameText) * 100.0f)));
    gate.Check(L"B7b-1 ContentFor(false) 名称色为暗（lum < 0.20）", lumOf(lightC.nameText) < 0.20f,
          L"lum=" + std::to_wstring((int)(lumOf(lightC.nameText) * 100.0f)));

    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 9;
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);
    gate.Check(L"B7b-1 主题：布局有效", lay.ok, L"");

    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    base.collapsed = false;
    base.expandProgress = 1.0;
    base.viewportOverride = lay.widget;
    for (int i = 0; i < 9 && i < (int)icons.size(); ++i) {
      RenderItem it;
      it.name = icons[(size_t)i].name;
      it.iconPng = icons[(size_t)i].png;
      it.missing = icons[(size_t)i].missing;
      base.items.push_back(it);
    }
    RenderInput darkIn = base, lightIn = base;
    darkIn.contentDark = true;
    lightIn.contentDark = false;

    RenderSurface sDark, sLight;
    const bool okD = renderer.Render(darkIn, &sDark);
    const bool okL = okD ? renderer.Render(lightIn, &sLight) : false;
    gate.Check(L"B7b-1 深浅两档均已出图", okL, L"");

    long long diff = -1;
    if (okL && sDark.w == sLight.w && sDark.h == sLight.h &&
        sDark.bgra.size() == sLight.bgra.size()) {
      diff = 0;
      for (size_t i = 0; i + 3 < sDark.bgra.size(); i += 4) {
        if (sDark.bgra[i] != sLight.bgra[i] || sDark.bgra[i + 1] != sLight.bgra[i + 1] ||
            sDark.bgra[i + 2] != sLight.bgra[i + 2] || sDark.bgra[i + 3] != sLight.bgra[i + 3]) {
          ++diff;
        }
      }
    }
    gate.Check(L"B7b-1 只翻主题 ⇒ 画面必须变化（≥200 像素）", diff >= 200,
          L"差异像素=" + std::to_wstring(diff) +
              L"（=0 ⇒ 渲染器没读 contentDark，面板上的主题行仍是'写而不读'）");

    // 名称带 = 每个格子的下部（图标下方那一块）；四周内缩 6px 避开玻璃镜面环
    int brightDark = 0, brightLight = 0;
    for (int i = 0; i < lay.itemsOnPage && i < 20; ++i) {
      const RECT c = lay.cells[(size_t)i];
      // 全部先化成 int：RECT 的成员是 LONG，混进 std::max 会触发 C2782/C2737（本轮实测）
      const int cellL = (int)c.left, cellR = (int)c.right, cellT = (int)c.top,
                cellB = (int)c.bottom;
      const int bandTop = cellT + (int)((cellB - cellT) * 0.58);
      const int x0 = std::max((int)lay.panel.left + 6, cellL + 2);
      const int x1 = std::min((int)lay.panel.right - 6, cellR - 2);
      const int y0 = std::max((int)lay.panel.top + 6, bandTop);
      const int y1 = std::min((int)lay.panel.bottom - 6, cellB - 1);
      if (x1 <= x0 || y1 <= y0) continue;
      brightDark += CountBrighterThan(sDark, x0, y0, x1, y1, 235.0);
      brightLight += CountBrighterThan(sLight, x0, y0, x1, y1, 235.0);
    }
    gate.Row(L"     名称带（9 格合计）「白到发白」像素：深=" + std::to_wstring(brightDark) + L" 浅=" +
        std::to_wstring(brightLight));
    gate.Check(L"B7b-1 深色档名称带必须有白字（亮像素 > 30）", brightDark > 30,
          L"亮像素=" + std::to_wstring(brightDark));
    gate.Check(L"B7b-1 浅色档禁止白字（亮像素不足深色档的 1/3）", brightLight * 3 < brightDark,
          L"深=" + std::to_wstring(brightDark) + L" 浅=" + std::to_wstring(brightLight));

    // ---- 方向判据：只看"两帧之间**变了**的像素"----
    //   为什么不用"名称带里的暗像素"直接比：带里混着**图标本身**的深色像素（cmd 黑窗口、
    //   计算器深色图标都在格子下部）—— 本轮实测深色档也数出 393 个，判据当场假红。
    //   图标在两帧里逐像素相同 ⇒ 只比较**变化像素**的明暗方向，等于把文字单独拎出来量。
    // 反色投影的亮度方向与字形相反。保留原判据，单独量无投影的前景色。
    darkIn.omitTextShadowForTest = lightIn.omitTextShadowForTest = true;
    RenderSurface inkDark, inkLight;
    const bool inkOk = okL && renderer.Render(darkIn, &inkDark) && renderer.Render(lightIn, &inkLight);
    int brighterInDark = 0, brighterInLight = 0;
    if (inkOk && inkDark.w == inkLight.w && inkDark.h == inkLight.h &&
        inkDark.bgra.size() == inkLight.bgra.size()) {
      for (size_t i = 0; i + 3 < inkDark.bgra.size(); i += 4) {
        const double ld = 0.114 * inkDark.bgra[i] + 0.587 * inkDark.bgra[i + 1] +
                          0.299 * inkDark.bgra[i + 2];
        const double ll = 0.114 * inkLight.bgra[i] + 0.587 * inkLight.bgra[i + 1] +
                          0.299 * inkLight.bgra[i + 2];
        if (ld - ll > 8.0) ++brighterInDark;
        else if (ll - ld > 8.0) ++brighterInLight;
      }
    }
    gate.Row(L"     变化像素方向：深色档更亮=" + std::to_wstring(brighterInDark) + L" · 浅色档更亮=" +
        std::to_wstring(brighterInLight));
    gate.Check(L"B7b-1 主题换档后文字必须变亮（深色档更亮的像素 > 100）", brighterInDark > 100,
          L"n=" + std::to_wstring(brighterInDark));
    gate.Check(L"B7b-1 浅色档必须是「变暗」而不是「变亮」（更亮像素不足 1/5）",
          brighterInLight * 5 < brighterInDark,
          L"深亮=" + std::to_wstring(brighterInDark) + L" 浅亮=" + std::to_wstring(brighterInLight));

    const std::wstring pd = dir + L"\\B7b1-theme-dark.png";
    const std::wstring pl = dir + L"\\B7b1-theme-light.png";
    gate.Check(L"B7b-1 浅/深主题对照图已写出",
          Renderer::SavePng(pd, sDark) && Renderer::SavePng(pl, sLight), pl);
  }
}

void Cases::GlassControls() {
  // ================= D77f（2026-10-27）：两个滑块**必须真的改像素** =================
  //   为什么加这条：上一轮我把 glassOpacity / veilStrength 接进了合成，但三个玻璃贴图
  //   缓存键里都没有它们 ⇒ 静态面板上"改了参数、贴图照用旧的" ⇒ 滑块假死。
  //   判据必须走**同一个 Renderer 连续渲染**（第二张会撞缓存），逐像素比差异。
  gate.Row(L"\n## D77f 滑块消费方（不透明度 / 白纱）");
  {
    LayoutInput li;
    li.grid = GridSpec{3, 3};
    li.itemCount = 0;                                  // 空面板：背景占主导，差异更纯
    li.anchor = MakeRect(200, 200, ScaleDipLocal(96, 96), ScaleDipLocal(96, 96));
    li.workArea = MakeRect(0, 0, ScaleDipLocal(1920, 96), ScaleDipLocal(1080, 96));
    li.dpi = 96;
    LayoutResult lay = LayoutEngine::Compute(li);

    // 合成背板：横向灰阶渐变（不依赖真实桌面；折射/模糊都不参与，只走已被模糊的口径）
    const int BW = 256, BH = 256;
    std::vector<uint8_t> bg((size_t)BW * (size_t)BH * 4, 0);
    for (int y = 0; y < BH; ++y) {
      for (int x = 0; x < BW; ++x) {
        const size_t i = ((size_t)y * (size_t)BW + (size_t)x) * 4;
        const uint8_t v = (uint8_t)(40 + x * 3 / 4);
        bg[i + 0] = v; bg[i + 1] = (uint8_t)(v * 3 / 4); bg[i + 2] = (uint8_t)(255 - v);
        bg[i + 3] = 255;
      }
    }
    BackdropInput bd;
    bd.bgra = bg.data();
    bd.w = BW;
    bd.h = BH;
    bd.stride = BW * 4;
    bd.screenRect = MakeRect(0, 0, BW, BH);

    RenderInput base;
    base.layout = lay;
    base.dpi = 96;
    base.collapsed = false;
    base.expandProgress = 1.0;
    base.viewportOverride = lay.widget;
    base.backdrop = bd;
    base.backdropSeq = 7;            // 固定序号：不让"背板变了"顶替掉我们要测的判据

    RenderInput oFull = base, oLow = base, vFull = base, vNone = base;
    oFull.glassOpacity = 1.0f;  oLow.glassOpacity = 0.35f;
    vFull.veilStrength = 1.0f;  vNone.veilStrength = 0.0f;

    auto pixelDiff = [](const RenderSurface& a2, const RenderSurface& b2) -> long long {
      if (a2.w != b2.w || a2.h != b2.h || a2.bgra.size() != b2.bgra.size()) return -1;
      long long d = 0;
      for (size_t i = 0; i + 3 < a2.bgra.size(); i += 4) {
        if (a2.bgra[i] != b2.bgra[i] || a2.bgra[i + 1] != b2.bgra[i + 1] ||
            a2.bgra[i + 2] != b2.bgra[i + 2] || a2.bgra[i + 3] != b2.bgra[i + 3]) ++d;
      }
      return d;
    };

    RenderSurface sFull, sLow, sVFull, sVNone;
    const bool okA = renderer.Render(oFull, &sFull);
    const bool okB = okA && renderer.Render(oLow, &sLow);      // 紧接上一张 ⇒ 撞缓存
    const bool okC = okB && renderer.Render(vFull, &sVFull);
    const bool okD = okC && renderer.Render(vNone, &sVNone);
    gate.Check(L"D77f 四张均出图", okD, L"");
    const long long dOp = okB ? pixelDiff(sFull, sLow) : -1;
    const long long dVeil = okD ? pixelDiff(sVFull, sVNone) : -1;
    gate.Check(L"D77f 不透明度 1.0 → 0.35 必须改像素（≥500 且 <100% 尺寸）", dOp >= 500,
          L"差异像素=" + std::to_wstring(dOp) +
              L"（=0 ⇒ 缓存键漏了 glassOpacity，滑块假死）");
    gate.Check(L"D77f 白纱 1.0 → 0.0 必须改像素（≥200）", dVeil >= 200,
          L"差异像素=" + std::to_wstring(dVeil) + L"（=0 ⇒ 缓存键漏了 veilStrength）");

    // 2026-12-29：展开态去不透明糊底后，glassOpacity=0.68 必须保持真实半透明（中心 alpha < 220）
    RenderInput oMid = base;
    oMid.glassOpacity = 0.68f;
    RenderSurface sMid;
    const bool okMidAlpha = renderer.Render(oMid, &sMid);
    const int cx = (lay.panel.left - lay.widget.left + lay.panel.right - lay.widget.left) / 2;
    const int cy = (lay.panel.top - lay.widget.top + lay.panel.bottom - lay.widget.top) / 2;
    const int midA = okMidAlpha ? sMid.AlphaAt(cx, cy) : -1;
    gate.Check(L"晶莹玻璃真透：展开态 glassOpacity=0.68 中心保持半透明（120 < A < 220）",
               okMidAlpha && midA > 120 && midA < 220,
               L"alpha=" + std::to_wstring(midA));

    // 2026-12-29 苹果原生光影：动态随动光向（lightShiftDeg）与双尺度透镜模糊
    RenderInput shiftZeroA = base, shiftZeroB = base, shiftPos = base;
    shiftZeroA.lightShiftDeg = 0.0f;
    shiftZeroB.lightShiftDeg = 0.0f;
    shiftPos.lightShiftDeg = 22.0f;
    RenderSurface sZ0, sZ1, sPos;
    const bool okShift = renderer.Render(shiftZeroA, &sZ0) &&
                         renderer.Render(shiftZeroB, &sZ1) &&
                         renderer.Render(shiftPos, &sPos);
    const long long dZero = okShift ? pixelDiff(sZ0, sZ1) : -1;
    const long long dShift = okShift ? pixelDiff(sZ0, sPos) : -1;
    gate.Check(L"随动光向：lightShiftDeg=0 确定性且 +22° 改变镜面高光分布（≥200px）",
               okShift && dZero == 0 && dShift >= 200,
               L"dZero=" + std::to_wstring(dZero) + L" dShift=" + std::to_wstring(dShift));

    // 双尺度透镜：中心使用平滑灰背板，sharpBgra 注入高频黑白条纹 ⇒ 边缘带对比度应明显抬升而中心保持柔和
    std::vector<uint8_t> flatBlur((size_t)BW * (size_t)BH * 4, 0);
    std::vector<uint8_t> crispStripe((size_t)BW * (size_t)BH * 4, 0);
    for (int y = 0; y < BH; ++y) {
      for (int x = 0; x < BW; ++x) {
        const size_t i = ((size_t)y * (size_t)BW + (size_t)x) * 4;
        flatBlur[i + 0] = flatBlur[i + 1] = flatBlur[i + 2] = 140;
        flatBlur[i + 3] = 255;
        const uint8_t sv = (((x / 4) + (y / 4)) & 1) ? 235 : 45;
        crispStripe[i + 0] = crispStripe[i + 1] = crispStripe[i + 2] = sv;
        crispStripe[i + 3] = 255;
      }
    }
    PlateSpec dualSpec;
    dualSpec.w = 240;
    dualSpec.h = 240;
    dualSpec.panelScreen = MakeRect(0, 0, 240, 240);
    dualSpec.radiusPx = 30.0f;
    dualSpec.scale = 1.0f;
    dualSpec.look = theme::LookForStrengthAndBlur(0.6f, 0.6f);
    dualSpec.opacity = 1.0f;

    BackdropView bdSingle;
    bdSingle.bgra = flatBlur.data();
    bdSingle.w = BW;
    bdSingle.h = BH;
    bdSingle.stride = BW * 4;
    bdSingle.screenRect = MakeRect(0, 0, BW, BH);

    BackdropView bdDual = bdSingle;
    bdDual.sharpBgra = crispStripe.data();
    bdDual.sharpW = BW;
    bdDual.sharpH = BH;
    bdDual.sharpStride = BW * 4;

    std::vector<uint8_t> pxSingle, pxDual;
    const bool okDual = ComposeGlass(bdSingle, dualSpec, &pxSingle) &&
                        ComposeGlass(bdDual, dualSpec, &pxDual);
    int edgeMaxDiff = 0;
    int centerMaxDiff = 0;
    if (okDual) {
      // 边缘折射带（距左缘 6px）应体现 sharpBgra 纹理，面板中心（120,120 附近）应保持 0 差
      for (int y = 60; y < 180; ++y) {
        const size_t ie = ((size_t)y * (size_t)dualSpec.w + 6u) * 4u;
        edgeMaxDiff = std::max(edgeMaxDiff, std::abs((int)pxDual[ie + 1] - (int)pxSingle[ie + 1]));
      }
      for (int y = 105; y < 135; ++y) {
        for (int x = 105; x < 135; ++x) {
          const size_t ic = ((size_t)y * (size_t)dualSpec.w + (size_t)x) * 4u;
          centerMaxDiff = std::max(centerMaxDiff, std::abs((int)pxDual[ic + 1] - (int)pxSingle[ic + 1]));
        }
      }
    }
    gate.Check(L"双尺度透镜：边缘带保留 sharpBgra 纹理（diff≥12）且中心完全柔化隔离（diff≤1）",
               okDual && edgeMaxDiff >= 12 && centerMaxDiff <= 1,
               L"edgeDiff=" + std::to_wstring(edgeMaxDiff) + L" centerDiff=" + std::to_wstring(centerMaxDiff));

    // ---- 2026-12-29 Apple Liquid Glass 观感保真回归（消重影 / 斜对角聚光 / 角部色散）----
    const int bevelX = (lay.panel.left - lay.widget.left) + 4;
    const int bevelA = okMidAlpha ? sMid.AlphaAt(bevelX, cy) : -1;
    gate.Check(L"液态玻璃消重影：glassOpacity=0.68 时边缘折射带高密封（A ≥ 225）且中心保半透",
               okMidAlpha && bevelA >= 225 && midA > 120 && midA < 220,
               L"bevelA=" + std::to_wstring(bevelA) + L" centerA=" + std::to_wstring(midA));

    // glassOpacity=0 时轮廓内必须保留 ≥1/255 命中 alpha，防止分层窗空白区鼠标穿透导致大窗口无法拖动
    RenderInput oZero = base;
    oZero.glassOpacity = 0.0f;
    RenderSurface sZero;
    const bool okZero = renderer.Render(oZero, &sZero);
    const int zeroCenterA = okZero ? sZero.AlphaAt(cx, cy) : -1;
    const int zeroBevelA = okZero ? sZero.AlphaAt(bevelX, cy) : -1;
    gate.Check(L"零不透明度防穿透：glassOpacity=0 时中心保底命中（1≤A≤5）且边缘折射可见（A≥140）",
               okZero && zeroCenterA >= 1 && zeroCenterA <= 5 && zeroBevelA >= 140,
               L"centerA=" + std::to_wstring(zeroCenterA) + L" bevelA=" + std::to_wstring(zeroBevelA));

    PlateSpec rimSpec;
    rimSpec.w = 240;
    rimSpec.h = 240;
    rimSpec.panelScreen = MakeRect(0, 0, 240, 240);
    rimSpec.radiusPx = 30.0f;
    rimSpec.scale = 1.0f;
    rimSpec.look = theme::DefaultLook();
    constexpr float kDiag = 0.70710678f;
    const float rimTL = RimAlphaAt(rimSpec, -kDiag, -kDiag, 0.8f);
    const float rimBR = RimAlphaAt(rimSpec, kDiag, kDiag, 0.8f);
    const float rimTR = RimAlphaAt(rimSpec, kDiag, -kDiag, 0.8f);
    const float rimTopMid = RimAlphaAt(rimSpec, 0.0f, -1.0f, 0.8f);
    gate.Check(L"液态玻璃斜对角聚光：左上主角与右下反光角镜面均明显高于非迎光对角及直边中点",
               rimTL > rimTR + 0.30f && rimBR > rimTR + 0.15f && rimTL > rimTopMid + 0.15f,
               L"TL=" + std::to_wstring((int)(rimTL * 100.0f)) + L"% BR=" +
                   std::to_wstring((int)(rimBR * 100.0f)) + L"% TR=" +
                   std::to_wstring((int)(rimTR * 100.0f)) + L"% topMid=" +
                   std::to_wstring((int)(rimTopMid * 100.0f)) + L"%");

    BackdropView bdChecker;
    bdChecker.bgra = crispStripe.data();
    bdChecker.w = BW;
    bdChecker.h = BH;
    bdChecker.stride = BW * 4;
    bdChecker.screenRect = MakeRect(0, 0, BW, BH);
    PlateSpec chromaOn = dualSpec;
    PlateSpec chromaOff = dualSpec;
    chromaOff.look.lens.chroma = 0.0f;
    std::vector<uint8_t> pxCOn, pxCOff;
    const bool okChroma = ComposeGlass(bdChecker, chromaOn, &pxCOn) &&
                          ComposeGlass(bdChecker, chromaOff, &pxCOff);
    int cornerSplit = 0;
    int innerStraightSplit = 0;
    if (okChroma) {
      auto rbDelta = [&](int x, int y) -> int {
        const size_t i = ((size_t)y * (size_t)dualSpec.w + (size_t)x) * 4u;
        const int onRB = (int)pxCOn[i + 2] - (int)pxCOn[i + 0];
        const int offRB = (int)pxCOff[i + 2] - (int)pxCOff[i + 0];
        return std::abs(onRB - offRB);
      };
      for (int y = 7; y <= 24; ++y) {
        for (int x = 7; x <= 24; ++x) {
          cornerSplit = std::max(cornerSplit, rbDelta(x, y));
        }
      }
      for (int y = 90; y <= 150; ++y) {
        for (int x = 16; x <= 21; ++x) {
          innerStraightSplit = std::max(innerStraightSplit, rbDelta(x, y));
        }
      }
    }
    gate.Check(L"液态玻璃角部色散：高曲率圆角边带色散强于直边内侧（Δ>8）",
               okChroma && cornerSplit > innerStraightSplit + 8,
               L"corner=" + std::to_wstring(cornerSplit) + L" innerStraight=" +
                   std::to_wstring(innerStraightSplit));
  }
}
}  // namespace mf::probe::render
