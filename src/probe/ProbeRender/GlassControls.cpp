#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"

namespace mf::probe::render {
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
  }
}

}  // namespace mf::probe::render
