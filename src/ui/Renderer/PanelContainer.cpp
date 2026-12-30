#include "ui/Renderer/PaintPass.h"
#include "ui/Renderer/Geometry.h"
#include "ui/GlassShader.h"
#include "ui/Material.h"

namespace mf {
using namespace drawing;

void Renderer::PaintPass::PreparePanel() {
  // KI-124：只算一次容器几何，条目布局可按内容包络扩边，再由 DrawPanelContainer 绘制和审计。
  // ---- D43：容器几何按形变进度 t 从"面板"收敛到"收起态的块" ----
  //   t = 1 → 面板（展开端，与静止展开态一致）
  //   t = 0 → 块  （收起端，与静止收起态一致）
  //   ⇒ 两端都**精确落在各自的静止态**上，末帧不再硬切。
  //
  //   ⚠⚠ 实现要点（我第一版在这里栽过，如实留痕）：
  //     容器是经 `curXf`（= fillXf，把 fillSrc **逐轴铺满窗口**）画下去的。
  //     若只把 `fillSrc` 改小，容器仍被**拉伸铺满**整个窗口 ⇒ 视觉是"一团圆糊满"，
  //     而不是"缩小的块"（实测 edgeMin=0、不透明 7327 vs 目标 3969）。
  //     ⇒ 正确做法：收敛**画下去的矩形本身**（`containerRect`，窗口坐标），
  //       并把该帧的容器变换改成 **Identity + 居中**，让矩形按自己的尺寸落在窗口里。
  //       这样 t→0 时容器就是"块在窗口中的位置与大小"，与静态收起态逐像素一致。
  //   ⚠ 只改容器，**不碰图标插值**（实测图标带早已逐值收敛；上一轮误判去改图标，越改越偏）。
  //   ⚠ D59（2026-10-21）：本矩形由 `RECT` 改为**浮点** —— 容器是用户看到的玻璃边框，
  //     若仍按整数取整，§57.3 的"末段台阶"会原样留在最显眼的那条边上
  //     （内容按小数缩放、容器按整数跳，等于把台阶从内部搬到了外框）。
  containerRect = RectF((float)in.layout.panel.left, (float)in.layout.panel.top,
                                    (float)in.layout.panel.right, (float)in.layout.panel.bottom);
  float radiusDip = (float)kPanelRadiusDip;
  //   ⚠ D53b：条件里必须**并上**"收起端过冲"（见 IsCollapseOvershoot 的说明）——
  //     否则过冲帧的容器会退回"面板铺满窗口"（半径 kPanelRadiusDip），与内容一起错。
  // ---- D67（2026-10-23）修「收起末帧圆角跳变」的真正缺口 ----
  //   旧条件 `hasFill && (morphT > 0 || IsCollapseOvershoot)` 漏掉了 **morphT 恰好落在 0** 的帧：
  //   实测（MF_TRACE_RADIUS=1）`hasFill=1 morphT=0.000000 rev=0 conv=0 rDip=30 rect=275x275
  //   vp=95x95` —— 窗口已经是块大小，容器却退回"整块面板矩形（275）"，
  //   画进 95 的窗口后圆角整个跑到窗口外 ⇒ 屏幕上是**方角**（轮廓 i1=2/i3=1/i6=0，
  //   正常帧 9/6/3）。这一帧就是用户看到的"圆角一跳"。
  //   正确判据与 morphT 无关：**只要本帧窗口还在生长（hasFill），容器就必须是收敛几何**；
  //   "用面板矩形 + fillXf 铺满"只对"窗口 == 面板"的静止帧成立（那时 hasFill=false）。
  //   `tt < 0.999` 的内层守卫仍然保留：tt→1（窗口≈面板）时自然回到面板口径，两端连续。
  if (hasFill) {
    const double tt = (in.morphT < 0.0) ? 0.0 : ((in.morphT > 1.0) ? 1.0 : in.morphT);
    // ---- D46：此处**试过**把收敛目标改成 `collapsedIconRect ∪ collapsedLabelRect`，
    //   结果是**错的、已回退**（如实留痕，免得后人再试）：
    //     `collapsedLabelRect` 是"标签的**可用槽位**"（D39 起被夹进 95px 方框，实测 ~95 宽），
    //     **不是**"标签文字的实际包围盒"。与块取并集后容器在终点涨到约 97x87，
    //     而不透明像素 3969 → **7846**，D43 端点保真当场报红。
    //   ⇒ 静止收起态的容器用的是收起布局里的 `layout.icon`（"块∪标签"的**紧**包围盒，62x83），
    //     它既不等于块、也不等于"块∪标签槽位"。要对齐三者必须让 LayoutEngine 额外产出
    //     "收起态**容器**矩形"（单一真源）—— 属下一步的布局改动，本轮不做。
    //   ⚠ 内容越界的问题**不靠**改收敛目标解决，而靠下面"按内容包络撑大容器"（D46 主修法）。
    const RECT blk = in.layout.collapsedIconRect;
    if (blk.right > blk.left && blk.bottom > blk.top && tt < 0.999) {
      // 固定画布包含展开区域和阴影，不能作为收起块的缩放基准。
      // 与微预览共用收起态包围盒，避免首帧容器和下方名称一起跳位。
      const RECT& vp = (in.viewportF.valid() && in.morphBlockRect.right > in.morphBlockRect.left &&
                        in.morphBlockRect.bottom > in.morphBlockRect.top)
                           ? in.morphBlockRect : in.viewportOverride;
      const float vpw = (float)(vp.right - vp.left);
      const float vph = (float)(vp.bottom - vp.top);
      //  D59：映射目标改用**浮点视口**（vw×vh + 偏移 vl/vt），与 fillXf 同一口径。
      const float kx = (vpw > 0.0f) ? (vw / vpw) : 1.0f;   // viewport → 当前视口
      const float ky = (vph > 0.0f) ? (vh / vph) : 1.0f;
      // 块相对 viewport 的偏移（layout 坐标）→ 乘 kx/ky 得窗口坐标
      const float exL = vl + (float)(blk.left - vp.left) * kx;
      const float exT = vt + (float)(blk.top - vp.top) * ky;
      const float exR = vl + (float)(blk.right - vp.left) * kx;
      const float exB = vt + (float)(blk.bottom - vp.top) * ky;
      // 收敛：从"铺满视口"插值到"块映射到视口后的矩形"
      const float mL = vl, mT = vt, mR = vl + vw, mB = vt + vh;
      const float u = (float)(1.0 - tt);
      containerRect = RectF(mL + (exL - mL) * u, mT + (exT - mT) * u,
                            mR + (exR - mR) * u, mB + (exB - mB) * u);
      // 圆角半径：与**静态收起态同源** —— 那里用 `块宽/4`（60px 块 ⇒ 15px）。
      //   ⚠ 不是 kCollapsedRadiusDip（24 DIP）—— 那个是给"块∪标签包围盒"用的；
      //     混用会让终点容器与静态态半径不一致（实测画面偏圆）。
      const float blkW = (float)(blk.right - blk.left);
      const float radiusAtEnd = blkW / 4.0f;              // px（与静态路径同式）
      radiusDip = (float)(kPanelRadiusDip * scale * tt + radiusAtEnd * (1.0 - tt));
      containerConverged = true;
    }
  } else if (in.resizeAnim && in.viewportF.valid()) {
    // 网格容量切换平滑过渡：玻璃容器严格跟随亚像素 viewportF，保持标准面板圆角
    containerRect = RectF(vl, vt, vl + vw, vt + vh);
    radiusDip = (float)kPanelRadiusDip * scale;
    containerConverged = true;
  }
  radiusDipFinal = radiusDip;
}

void Renderer::PaintPass::DrawPanelContainer(const D2D1::Matrix3x2F& xf) {
  // ⚠ 半径单位：容器画在**窗口坐标**（Identity）时要用 px；
  //   经 fillXf（局部→窗口）时要用 DIP×scale。故这里按是否收敛分别处理。
  const float radiusPx = containerConverged ? radiusDipFinal : radiusDipFinal * scale;
  // ⚠⚠ 两套坐标系，别混（我第一版就在这里错）：
  //   · 收敛分支（containerConverged）：containerRect 已是**窗口坐标** ⇒ **不减 origin**，
  //     且该帧用 Identity 变换 ⇒ 直接用。
  //   · 未收敛（静止/普通展开态）：containerRect = in.layout.panel，是 **layout 坐标**
  //     ⇒ 必须减 origin（RoundedLocal 的既有语义），且变换是 curXf/fillXf。
  const D2D1_RECT_F cr = containerConverged ? containerRect : ToLocalF(containerRect, origin);
  const D2D1_ROUNDED_RECT panelRR = D2D1::RoundedRect(cr, radiusPx, radiusPx);
  const bool appleLook = (in.glassStyle == RenderInput::GlassStyle::AppleFolder);
  const bool sampleLook = (in.glassStyle == RenderInput::GlassStyle::Sample);
  // Apple 试验：连续圆角路径（默认路径不创建；命中测试/断言仍走圆弧口径）
  ComPtr<ID2D1PathGeometry> sqBase, sqInner;
  if (appleLook && owner.impl_->d2d) {
    sqBase = MakeSquirclePath(owner.impl_->d2d.Get(), panelRR.rect, radiusPx);
    const D2D1_RECT_F inRect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                                          panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
    sqInner = MakeSquirclePath(owner.impl_->d2d.Get(), inRect, std::max(0.0f, radiusPx - 1.0f));
  }

  // ---- B7a-2：玻璃背板（已 blur + saturation 的 BGRA）----
  //   ⚠ 必须在 **Identity** 下画：背板是"屏幕上的真实像素"，窗口长大时应当**原地露出更多桌面**，
  //     而不是跟着容器一起缩放（B7a-2 B 段复检发现：画在 xf 内会把壁纸整体拉大，观感是"背景在放大"）。
  //   做法：把当前容器矩形经 xf 映射到窗口坐标 → 用它做圆角裁剪；背板本身按
  //   `screen - origin` 原样落位（Identity），于是只有"裁剪窗口"在长大。
  // cr（局部坐标）→ 窗口坐标。背板裁剪框与玻璃贴图**共用这一份映射**（不各算一遍）。
  auto xfRect = [&](const D2D1_RECT_F& r) {
    const float xs[4] = {r.left, r.right, r.left, r.right};
    const float ys[4] = {r.top, r.top, r.bottom, r.bottom};
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int i = 0; i < 4; ++i) {
      const float x = xs[i] * xf._11 + ys[i] * xf._21 + xf._31;
      const float y = xs[i] * xf._12 + ys[i] * xf._22 + xf._32;
      minx = std::min(minx, x);
      miny = std::min(miny, y);
      maxx = std::max(maxx, x);
      maxy = std::max(maxy, y);
    }
    return RectF(minx, miny, maxx, maxy);
  };
  // 2026-12-29（晶莹水晶玻璃）：不再在玻璃贴图下方先铺一层不透明模糊背板，
  // 否则展开态会吃掉 glassOpacity 的真实桌面透射（与收起态同口径）；仅在贴图未生成时作兜底。
  auto drawBackdropFallback = [&]() {
    if (!in.backdrop.valid()) return;
    const D2D1_RECT_F wr = xfRect(cr);
    const float rs = 0.5f * (std::fabs(xf._11) + std::fabs(xf._22));
    const D2D1_ROUNDED_RECT clipRR = D2D1::RoundedRect(wr, radiusPx * rs, radiusPx * rs);
    ComPtr<ID2D1RoundedRectangleGeometry> geo;
    ID2D1Geometry* clipGeo = (appleLook && sqBase) ? (ID2D1Geometry*)sqBase.Get() : nullptr;
    if (!clipGeo && owner.impl_->d2d &&
        SUCCEEDED(owner.impl_->d2d->CreateRoundedRectangleGeometry(clipRR, geo.GetAddressOf()))) {
      clipGeo = geo.Get();
    }
    if (clipGeo) {
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      DrawBackdropBitmap(rt, in.backdrop, origin, clipGeo);
      rt->SetTransform(xf);
    }
  };
  rt->SetTransform(xf);
  // ---- 2026-10-22 iOS 26：**整块玻璃改走逐像素合成** ----
  //   （透镜弯折 + 三通道色散 + 法线驱动的镜面环 + 贴轮廓的内阴影 + squircle 掩码）
  //   为什么要按"终态面板几何"做缓存：透镜是逐像素的，动画期每帧重算会吃光帧预算；
  //   而玻璃变小本来就该按比例变浅 ⇒ 把一张终态贴图缩进当前容器矩形，物理与性能都对。
  //   ⚠ 必须在 Identity 下画：贴图里的位移量是按**屏幕像素**标定的，
  //     再叠一次 xf 会把折射带整体拉长（观感从"边缘弯了"退化成"边缘糊了"）。
  bool plateDrawn = in.noGlassBody;   // G4：内容层不画玻璃体（GPU 玻璃层提供）
  {
    const RECT panel = in.layout.panel;
    const int pw = panel.right - panel.left;
    const int ph = panel.bottom - panel.top;
    const float nominalRadiusPx = (float)kPanelRadiusDip * scale;
    if (!in.noGlassBody && pw > 8 && ph > 8) {
      const uint32_t stamp = BackdropStamp(in.backdrop);
      // ⚠ 坐标口径：`layout` 全部是**屏幕坐标**（origin 只是"屏幕 → 窗口"的平移量）。
      //   背板也是按 `bd.screenRect - origin` 落位的，所以这里的采样矩形直接用 panel，
      //   **不能**再加 origin —— 那会把透镜错开一个窗口宽，边缘采到面板外的错误位置。
      const RECT pscr = panel;
      const bool sameScreen = owner.impl_->plateScreen.left == pscr.left &&
                              owner.impl_->plateScreen.top == pscr.top &&
                              owner.impl_->plateScreen.right == pscr.right &&
                              owner.impl_->plateScreen.bottom == pscr.bottom;
      // 失效判据：有抓帧服务时用**序号**（每交付一帧就变，精确）；
      //   没有服务（seq 恒 0）时才退回稀疏像素戳。
      //   ⚠ 只用像素戳会漏"背后窗口在动但没碰到 16 个采样点"⇒ 玻璃停在旧画面。
      const bool contentChanged = (in.backdropSeq != 0)
                                      ? (owner.impl_->plateSeq != in.backdropSeq)
                                      : (owner.impl_->plateStamp != stamp);
      // 固定画布可能大于终态窗口，必须在同一局部坐标系下比较四条边（未收敛时按 xf 映射到窗口坐标）。
      const D2D1_RECT_F dst = ToLocal(panel, origin);
      const D2D1_RECT_F curWinRect = containerConverged ? cr : xfRect(cr);
      const float remaining =
          (std::max)({std::fabs(curWinRect.left - dst.left), std::fabs(curWinRect.top - dst.top),
                      std::fabs(curWinRect.right - dst.right), std::fabs(curWinRect.bottom - dst.bottom)});
      const bool morphingNow = (in.morphT > 0.0 || IsCollapseOvershoot(in));
      const bool atPanel = !morphingNow || remaining <= 0.75f;
      const float qLightShift =
          (std::fabs(in.lightShiftDeg) < 0.05f)
              ? 0.0f
              : std::round(std::clamp(in.lightShiftDeg, -28.0f, 28.0f) / 0.35f) * 0.35f;
      bool rebuild = !owner.impl_->plateBmp ||
                     ((atPanel || !containerConverged) && (owner.impl_->plateW != pw || owner.impl_->plateH != ph ||
                     std::fabs(owner.impl_->plateRadiusPx - nominalRadiusPx) > 0.25f ||
                     std::fabs(owner.impl_->plateStrength - in.glassStrength) > 1.0e-4f ||
                     std::fabs(owner.impl_->plateBlur - in.backdropBlur) > 1.0e-4f ||
                     std::fabs(owner.impl_->plateOpacity - in.glassOpacity) > 1.0e-4f ||
                     std::fabs(owner.impl_->plateVeil - in.veilStrength) > 1.0e-4f ||
                     std::fabs(owner.impl_->plateLightShift - qLightShift) > 0.01f ||
                     contentChanged || !sameScreen));
      // ⚠ 2026-10-22 试过"形变期不重建"来省预算，**已撤回**：
      //   形变期的容器矩形每帧在变，复用上一帧的贴图会让"背板屏幕对齐"当场破
      //   （门禁实测竖线落在 15 而不是 29）。省 3–5ms/帧 不值这个正确性代价。
      //   要用性能换，只能换呈现 API（GPU 贴图 + 位移着色器），不能在这里做局部优化。
      if (rebuild) {
        PlateSpec spec;
        spec.w = pw;
        spec.h = ph;
        spec.panelScreen = pscr;
        spec.radiusPx = nominalRadiusPx;
        spec.scale = scale;
        spec.look = LookForInput(in);
        spec.opacity = in.glassOpacity;
        spec.lightShiftDeg = qLightShift;
        std::vector<uint8_t> px;
        if (ComposeGlass(in.backdrop, spec, &px)) {
          const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
          ComPtr<ID2D1Bitmap> bmp;
          if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)pw, (UINT32)ph), px.data(),
                                         (UINT32)pw * 4, props, bmp.GetAddressOf()))) {
            owner.impl_->plateBmp = bmp;
            owner.impl_->plateW = pw;
            owner.impl_->plateH = ph;
            owner.impl_->plateRadiusPx = nominalRadiusPx;
            owner.impl_->plateStrength = in.glassStrength;
            owner.impl_->plateBlur = in.backdropBlur;
            owner.impl_->plateOpacity = in.glassOpacity;
            owner.impl_->plateVeil = in.veilStrength;
            owner.impl_->plateLightShift = qLightShift;
            owner.impl_->plateStamp = stamp;
            owner.impl_->plateSeq = in.backdropSeq;
            owner.impl_->plateScreen = pscr;
          }
        }
      }
      if (owner.impl_->plateBmp) {
        // ⚠ 落位口径（2026-10-22 门禁当场抓到过一次真回归）：
        //   贴图必须**按它在屏幕上的矩形**落位，不能缩放进当前容器矩形。
        //   缩进去的后果是"形变期背景跟着放大"—— B7a-2 B 段复检已经定性过这条路是错的
        //   （观感是壁纸在膨胀，而不是玻璃在长大）。形变期正确的做法是：
        //   玻璃**原地**铺着，用当前容器的形状去**裁**它 ⇒ 露出的桌面始终 1:1。
        // 不足一个像素时直接复用静止贴图，落定无需换图或再次合成。
        if (atPanel) {
          rt->SetTransform(D2D1::Matrix3x2F::Identity());
          rt->DrawBitmap(owner.impl_->plateBmp.Get(), dst, 1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
          rt->SetTransform(xf);
          plateDrawn = true;
        } else {
          // ---- D68（2026-10-23，用户裁定）：形变期玻璃改为**按当前容器尺寸逐帧合成** ----
          //   旧做法（铺终态 275 贴图 + 圆弧裁剪）实测两大问题（用户原话：
          //   「贴图还只有初始和最后有」）：
          //     ① 中段看到的是大玻璃**中间一小块** —— 透镜带/镜面环/内阴影全按 275 标定，
          //        在 95px 窗口里全在窗外 ⇒ 玻璃观感只有首末两态有，中段是"平面裁剪"；
          //     ② 裁剪是圆弧、两端掩码是 squircle，不同族 ⇒ 圆角在过渡中"换形状"。
          //   新做法：每帧以**当前容器矩形**为 spec 出一张新玻璃（squircle 掩码 +
          //     当前插值半径），Identity 下 1:1 落位，**不再裁剪** —— 玻璃随窗口一起"长"。
          //     背板采样按容器的屏幕矩形对齐 ⇒ 露出的桌面始终 1:1（B7a-2 B 段结论保留，
          //     不会出现"壁纸跟着放大"）。
          //   成本：≤275×275 ≈ 7.6 万像素 ≈ 2–3ms/帧（14.7 万像素实测 2–5ms），
          //     动画约 15 帧；B7c 实测帧瓶颈在 vsync 等待 ⇒ 预算有余。
          //   端点连续：tt→1 与静止面板贴图同参；tt→0 与收起块贴图同一半径公式（块宽/4）。
          bool morphGlassDrawn = false;
          if (containerConverged && owner.impl_->d2d) {
            const float cwW = containerRect.right - containerRect.left;
            const float cwH = containerRect.bottom - containerRect.top;
            const int iw = (int)(cwW + 0.5f);
            const int ih = (int)(cwH + 0.5f);
            if (iw > 8 && ih > 8) {
              const bool hasBg = in.backdrop.valid();
              const LONG left = origin.left + (LONG)std::lround(containerRect.left);
              const LONG top = origin.top + (LONG)std::lround(containerRect.top);
              const RECT sampleRect{left, top, left + iw, top + ih};
              // 末段提前恢复原分辨率，避免最后一帧壁纸细节和高光突然跳变；同时避免过早全分辨率重建顶穿 120Hz 预算。
              const bool halfRes = (iw * ih > 150 * 150) && remaining > 4.0f * scale;
              const bool cacheHit =
                  owner.impl_->morphBmp &&
                  owner.impl_->morphHalfRes == halfRes &&
                  owner.impl_->morphSeq == in.backdropSeq &&
                  owner.impl_->morphStamp == stamp &&
                  (!hasBg || EqualRect(&sampleRect, &owner.impl_->morphScreen)) &&
                  std::fabs((float)iw - (float)owner.impl_->morphW) <= 8.0f &&
                  std::fabs((float)ih - (float)owner.impl_->morphH) <= 8.0f &&
                  std::fabs(radiusPx - owner.impl_->morphRadius) <= 4.0f &&
                  std::fabs(in.glassStrength - owner.impl_->morphStrength) < 1.0e-3f &&
                  std::fabs(in.backdropBlur - owner.impl_->morphBlur) < 1.0e-3f &&
                  std::fabs(in.glassOpacity - owner.impl_->morphOpacity) < 1.0e-4f &&
                  std::fabs(in.veilStrength - owner.impl_->morphVeil) < 1.0e-4f &&
                  std::fabs(qLightShift - owner.impl_->morphLightShift) <= 0.01f;
              if (cacheHit) {
                rt->SetTransform(D2D1::Matrix3x2F::Identity());
                rt->DrawBitmap(owner.impl_->morphBmp.Get(), containerRect, 1.0f,
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                rt->SetTransform(xf);
                morphGlassDrawn = true;
                plateDrawn = true;
              }
              // ---- D72b：形变期**半分辨率合成** ----
              //   收缩早期尺寸步长 >8px ⇒ 每帧都缓存未命中，275² 全分辨率合成 3.65ms
              //   把工作顶过 8.33ms 合成边界（实测收缩前 3 帧连续 16–17ms 间隔）。
              //   玻璃 = 中性基底 + 边带渐变（无背板），2× 放大只让边缘柔化 ~2px，
              //   运动中不可辨；静止端点走全分辨率路径不受影响。
              //   ⚠ 绝对像素值（band/rim/innerShadow）按同比例减半 ⇒ 放大后与全分辨率同宽。
              const int cw = halfRes ? (iw + 1) / 2 : iw;
              const int ch = halfRes ? (ih + 1) / 2 : ih;
              const float geomScale = halfRes ? (float)cw / (float)iw : 1.0f;
              PlateSpec spec;
              spec.w = cw;
              spec.h = ch;
              // 容器矩形是**窗口坐标**浮点（收敛分支口径）⇒ 加回 origin 得屏幕矩形，
              //   背板按它对齐采样。宽高用 iw/ih 回填，保证与贴图像素一一对应。
              spec.panelScreen = sampleRect;
              spec.radiusPx = radiusPx * geomScale;   // 与容器几何同一半径 ⇒ 轮廓与掩码同族同值
              spec.scale = scale * geomScale;
              spec.look = LookForInput(in);
              spec.opacity = in.glassOpacity;
              spec.lightShiftDeg = qLightShift;
              // 形变期铃形液态张力：展开/收起中段轻柔增强折射张力与扫光，两端点（morphT=0/1）严格归零。
              const float morphTension =
                  std::sin((float)std::clamp(in.morphT, 0.0, 1.0) * 3.14159265f);
              if (morphTension > 0.001f) {
                spec.look.lens.peakDispDip *= (1.0f + 0.18f * morphTension);
                spec.lightShiftDeg = std::clamp(spec.lightShiftDeg + 8.0f * morphTension, -28.0f, 28.0f);
              }
              // 形变运动期（半分辨率/逐帧重建）跳过双尺度二次采样以守住 120Hz 8.33ms 预算；
              // 静止展开态与收起态均保留完整双尺度透镜采样。
              BackdropView morphBd = in.backdrop;
              morphBd.sharpBgra = nullptr;
              morphBd.sharpW = morphBd.sharpH = morphBd.sharpStride = 0;
              std::vector<uint8_t> px;
              const bool composed = !cacheHit && ComposeGlass(morphBd, spec, &px);
              if (composed) {
                const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                ComPtr<ID2D1Bitmap> bmp;
                if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)cw, (UINT32)ch), px.data(),
                                               (UINT32)cw * 4, props, bmp.GetAddressOf()))) {
                  rt->SetTransform(D2D1::Matrix3x2F::Identity());
                  // 贴图自带 squircle 掩码 ⇒ 1:1 落位即可，不需要任何裁剪层
                  rt->DrawBitmap(bmp.Get(), containerRect, 1.0f,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                  rt->SetTransform(xf);
                  owner.impl_->morphBmp = bmp;
                  owner.impl_->morphScreen = sampleRect;
                  owner.impl_->morphSeq = in.backdropSeq;
                  owner.impl_->morphStamp = stamp;
                  owner.impl_->morphHalfRes = halfRes;
                  owner.impl_->morphW = iw;
                  owner.impl_->morphH = ih;
                  owner.impl_->morphRadius = radiusPx;
                  owner.impl_->morphStrength = in.glassStrength;
                  owner.impl_->morphBlur = in.backdropBlur;
                  owner.impl_->morphOpacity = in.glassOpacity;
                  owner.impl_->morphVeil = in.veilStrength;
                  owner.impl_->morphLightShift = qLightShift;
                  morphGlassDrawn = true;
                  plateDrawn = true;   // 新玻璃已含全部观感 ⇒ 跳过旧叠层
                }
              }
            }
          }
          if (!morphGlassDrawn) {
            // 兜底（合成失败 / 未收敛的 tt→1 帧）：旧的"铺终态贴图 + 圆弧裁剪"路径
            ComPtr<ID2D1RoundedRectangleGeometry> pgeo;
            if (owner.impl_->d2d && SUCCEEDED(owner.impl_->d2d->CreateRoundedRectangleGeometry(
                                  D2D1::RoundedRect(cr, radiusPx, radiusPx), pgeo.GetAddressOf()))) {
              ComPtr<ID2D1Layer> clayer;
              if (SUCCEEDED(rt->CreateLayer(nullptr, clayer.GetAddressOf()))) {
                rt->SetTransform(D2D1::Matrix3x2F::Identity());
                rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), pgeo.Get()),
                              clayer.Get());
                rt->DrawBitmap(owner.impl_->plateBmp.Get(), dst, 1.0f,
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                rt->PopLayer();
                rt->SetTransform(xf);
                plateDrawn = true;
              }
            }
          }
        }
      }
    }
  }
  // 旧的一套叠层（样板 specular / 染色 / 描边 / 高光 / 内阴影 / 外投影）在贴图生效时**整体跳过**。
  // 贴图路径跳过旧的两圈模拟投影描边。SetShadowMarginDip(10) 已为轮廓外的投影预留 10 DIP。
  if (!plateDrawn) {
  drawBackdropFallback();
  auto fillShape = [&](ID2D1Brush* b) {
    if (appleLook && sqBase) {
      rt->FillGeometry(sqBase.Get(), b);
    } else {
      rt->FillRoundedRectangle(panelRR, b);
    }
  };
  auto strokeBase = [&](ID2D1Brush* b, float w) {
    if (appleLook && sqBase) {
      rt->DrawGeometry(sqBase.Get(), b, w);
    } else {
      rt->DrawRoundedRectangle(panelRR, b, w);
    }
  };
  // ---- 2026-10-22：样板镜面层（@avenra/liquid-glass `computeSpecular`）----
  //   库的滤镜链：blur → 位移 → 饱和 → **镜面层 screen 叠加（slope .80）**。
  //   对白色高光，screen 与普通 alpha 合成等价；这里在 tint **之前**画，符合库的叠层顺序。
  if (sampleLook) {
    const int sw = (int)std::lround(panelRR.rect.right - panelRR.rect.left);
    const int sh = (int)std::lround(panelRR.rect.bottom - panelRR.rect.top);
    if (sw > 0 && sh > 0) {
      if (!owner.impl_->specularBmp || owner.impl_->specularW != sw || owner.impl_->specularH != sh ||
          std::fabs(owner.impl_->specularRadius - radiusPx) > 0.5f) {
        std::vector<uint8_t> buf;
        if (BuildSpecularImage(sw, sh, radiusPx, &buf)) {
          const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_STRAIGHT));
          ComPtr<ID2D1Bitmap> bmp;
          if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)sw, (UINT32)sh), buf.data(),
                                         (UINT32)sw * 4, props, bmp.GetAddressOf()))) {
            owner.impl_->specularBmp = bmp;
            owner.impl_->specularW = sw;
            owner.impl_->specularH = sh;
            owner.impl_->specularRadius = radiusPx;
          }
        }
      }
      if (owner.impl_->specularBmp) {
        ComPtr<ID2D1RoundedRectangleGeometry> sgeo;
        if (owner.impl_->d2d &&
            SUCCEEDED(owner.impl_->d2d->CreateRoundedRectangleGeometry(panelRR, sgeo.GetAddressOf()))) {
          ComPtr<ID2D1Layer> slayer;
          if (SUCCEEDED(rt->CreateLayer(nullptr, slayer.GetAddressOf()))) {
            rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), sgeo.Get()), slayer.Get());
            rt->DrawBitmap(owner.impl_->specularBmp.Get(), panelRR.rect, 0.80f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt->PopLayer();
          }
        }
      }
    }
  }
  {
    D2D1_GRADIENT_STOP stops[2]{};
    stops[0].position = 0.0f;
    stops[0].color = Rgba(16, 17, 22, 0.30f);
    stops[1].position = 1.0f;
    stops[1].color = Rgba(16, 17, 22, 0.16f);
    ComPtr<ID2D1GradientStopCollection> coll;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, coll.GetAddressOf()))) {
      ComPtr<ID2D1LinearGradientBrush> lg;
      D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp{};
      lp.startPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.top);
      lp.endPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.bottom);
      if (SUCCEEDED(rt->CreateLinearGradientBrush(lp, coll.Get(), lg.GetAddressOf()))) {
        fillShape(lg.Get());
      }
    }
  }
  brush->SetColor(Rgba(255, 255, 255, 0.07f));
  fillShape(brush.Get());
  if (appleLook) {
    // Apple 控制中心：玻璃体更暗、更"实"（在 blur 背板上再压一层冷黑）。
    //   参考图里控制中心的玻璃是"深色磨砂"；只加 .12 在浅色壁纸上仍偏透，故取 .24。
    brush->SetColor(Rgba(8, 10, 16, 0.06f));
    fillShape(brush.Get());
    // 方向性边光：左上最亮 → 右下几乎消失（Apple 玻璃的主高光不是均匀描边）。
    D2D1_GRADIENT_STOP rs[3]{};
    rs[0].position = 0.0f;
    rs[0].color = Rgba(255, 255, 255, 0.55f);
    rs[1].position = 0.45f;
    rs[1].color = Rgba(255, 255, 255, 0.20f);
    rs[2].position = 1.0f;
    rs[2].color = Rgba(255, 255, 255, 0.08f);
    ComPtr<ID2D1GradientStopCollection> rcoll;
    if (SUCCEEDED(rt->CreateGradientStopCollection(rs, 3, rcoll.GetAddressOf()))) {
      D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES rp{};
      rp.startPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.top);
      rp.endPoint = D2D1::Point2F(panelRR.rect.right, panelRR.rect.bottom);
      ComPtr<ID2D1LinearGradientBrush> rb;
      if (SUCCEEDED(rt->CreateLinearGradientBrush(rp, rcoll.Get(), rb.GetAddressOf()))) {
        strokeBase(rb.Get(), 1.25f);
      }
    }
  } else {
    brush->SetColor(Rgba(255, 255, 255, 0.34f));
    rt->DrawRoundedRectangle(panelRR, brush.Get(), 1.0f);
  }
  // ---- B7a-2 保底材质：顶缘内高光 + 边缘镜面 ----
  //   契约：UI-v8 §3 tokens `--glass-hi: inset 0 1px 1px rgba(255,255,255,.60)`；
  //   镜面强度 = `specularSlope`（soft = 0.80）。这里不依赖抓帧，纯自绘：
  //   在描边内侧再画一圈**竖向渐变**的 1px 描边 —— 顶部亮（.55 × slope）、底部几乎为零，
  //   视觉上等价于"顶缘高光 + 边缘镜面"，且不会在深色壁纸上"化开"。
  {
    const float spec = appleLook ? 0.90f : (sampleLook ? 1.09f : 0.80f);
    D2D1_GRADIENT_STOP hs[3]{};
    hs[0].position = 0.0f;
    hs[0].color = Rgba(255, 255, 255, 0.55f * spec);
    hs[1].position = 0.22f;
    hs[1].color = Rgba(255, 255, 255, 0.16f * spec);
    hs[2].position = 1.0f;
    hs[2].color = Rgba(255, 255, 255, 0.02f * spec);
    ComPtr<ID2D1GradientStopCollection> hcoll;
    if (SUCCEEDED(rt->CreateGradientStopCollection(hs, 3, hcoll.GetAddressOf()))) {
      D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES hp{};
      hp.startPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.top);
      hp.endPoint = D2D1::Point2F(panelRR.rect.left, panelRR.rect.bottom);
      ComPtr<ID2D1LinearGradientBrush> hg;
      if (SUCCEEDED(rt->CreateLinearGradientBrush(hp, hcoll.Get(), hg.GetAddressOf()))) {
        D2D1_ROUNDED_RECT inner = panelRR;
        inner.rect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                                 panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
        inner.radiusX = std::max(0.0f, panelRR.radiusX - 1.0f);
        inner.radiusY = std::max(0.0f, panelRR.radiusY - 1.0f);
        if (appleLook && sqInner) {
          rt->DrawGeometry(sqInner.Get(), hg.Get(), 1.25f);
        } else {
          rt->DrawRoundedRectangle(inner, hg.Get(), appleLook ? 1.5f : 1.0f);
        }
      }
    }
  }
  if (sampleLook) {
    // 样板 `--glass-lo: inset 0 -1px 2px rgba(0,0,0,.28)`：底缘 1px 压暗
    D2D1_ROUNDED_RECT inner = panelRR;
    inner.rect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                             panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
    inner.radiusX = std::max(0.0f, panelRR.radiusX - 1.0f);
    inner.radiusY = std::max(0.0f, panelRR.radiusY - 1.0f);
    D2D1_GRADIENT_STOP bs[2]{};
    bs[0].position = 0.0f;   // 底
    bs[0].color = Rgba(0, 0, 0, 0.28f);
    bs[1].position = 1.0f;   // 顶
    bs[1].color = Rgba(0, 0, 0, 0.0f);
    ComPtr<ID2D1GradientStopCollection> bcoll;
    if (SUCCEEDED(rt->CreateGradientStopCollection(bs, 2, bcoll.GetAddressOf()))) {
      D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES bp{};
      bp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom);
      bp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.top);
      ComPtr<ID2D1LinearGradientBrush> db;
      if (SUCCEEDED(rt->CreateLinearGradientBrush(bp, bcoll.Get(), db.GetAddressOf()))) {
        rt->DrawRoundedRectangle(inner, db.Get(), 1.5f);
      }
    }
  }
  if (appleLook) {
    D2D1_ROUNDED_RECT inner = panelRR;
    inner.rect = D2D1::RectF(panelRR.rect.left + 1.0f, panelRR.rect.top + 1.0f,
                             panelRR.rect.right - 1.0f, panelRR.rect.bottom - 1.0f);
    inner.radiusX = std::max(0.0f, panelRR.radiusX - 1.0f);
    inner.radiusY = std::max(0.0f, panelRR.radiusY - 1.0f);
    D2D1_GRADIENT_STOP bs[2]{};
    bs[0].position = 0.0f;   // 底
    bs[0].color = Rgba(0, 0, 0, 0.22f);
    bs[1].position = 1.0f;   // 顶
    bs[1].color = Rgba(0, 0, 0, 0.0f);
    ComPtr<ID2D1GradientStopCollection> bcoll;
    if (SUCCEEDED(rt->CreateGradientStopCollection(bs, 2, bcoll.GetAddressOf()))) {
      D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES bp{};
      bp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom);
      bp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.top);
      ComPtr<ID2D1LinearGradientBrush> db;
      if (SUCCEEDED(rt->CreateLinearGradientBrush(bp, bcoll.Get(), db.GetAddressOf()))) {
        if (appleLook && sqInner) {
          rt->DrawGeometry(sqInner.Get(), db.Get(), 1.25f);
        } else {
          rt->DrawRoundedRectangle(inner, db.Get(), 1.5f);
        }
      }
    }
    // 外侧柔光：两层极低 alpha，模拟玻璃周围的光晕（控制中心在深色壁纸上有这一圈）
    for (int i = 1; i <= 2; ++i) {
      D2D1_ROUNDED_RECT g = panelRR;
      const float e = 0.8f * (float)i;
      g.rect = D2D1::RectF(panelRR.rect.left - e, panelRR.rect.top - e,
                           panelRR.rect.right + e, panelRR.rect.bottom + e);
      g.radiusX = panelRR.radiusX + e;
      g.radiusY = panelRR.radiusY + e;
      brush->SetColor(Rgba(255, 255, 255, i == 1 ? 0.06f : 0.02f));
      if (appleLook && owner.impl_->d2d) {
        ComPtr<ID2D1PathGeometry> gp =
            MakeSquirclePath(owner.impl_->d2d.Get(), g.rect, g.radiusX);
        if (gp) {
          rt->DrawGeometry(gp.Get(), brush.Get(), 1.0f);
          continue;
        }
      }
      rt->DrawRoundedRectangle(g, brush.Get(), 1.0f);
    }
    // 外侧投影：向下 3/6px 的两层暗描边（无 D2D Shadow effect 时的近似；
    //   控制中心在浅色壁纸上能看到玻璃下方的暗边）
    for (int i = 1; i <= 2; ++i) {
      D2D1_ROUNDED_RECT s = panelRR;
      const float dy = 2.0f * (float)i;
      s.rect = D2D1::RectF(panelRR.rect.left, panelRR.rect.top + dy, panelRR.rect.right,
                           panelRR.rect.bottom + dy);
      brush->SetColor(Rgba(0, 0, 0, i == 1 ? 0.08f : 0.04f));
      if (appleLook && owner.impl_->d2d) {
        ComPtr<ID2D1PathGeometry> gp =
            MakeSquirclePath(owner.impl_->d2d.Get(), s.rect, s.radiusX);
        if (gp) {
          rt->DrawGeometry(gp.Get(), brush.Get(), 2.0f);
          continue;
        }
      }
      rt->DrawRoundedRectangle(s, brush.Get(), 2.0f);
    }
  }
  }  // if (!plateDrawn)
  // 审计：局部矩形四角与半径经**同一个矩阵**映射到 viewport（缩放矩阵下半径按 |_11|/|_22| 缩放）
  const D2D1_RECT_F pl = panelRR.rect;
  const float x0 = pl.left * xf._11 + pl.top * xf._21 + xf._31;
  const float y0 = pl.left * xf._12 + pl.top * xf._22 + xf._32;
  const float x1 = pl.right * xf._11 + pl.bottom * xf._21 + xf._31;
  const float y1 = pl.right * xf._12 + pl.bottom * xf._22 + xf._32;
  // 审计半径必须与**真正画下去的**一致（D43 起半径随形变收敛；不同步会报出与画面
  //   不符的半径 ⇒ 假告警）。同样按"是否走 Identity"区分单位。
  const float rr = containerConverged ? radiusDipFinal : radiusDipFinal * scale;
  owner.AuditContainer(x0, y0, x1, y1, rr * (xf._11 < 0 ? -xf._11 : xf._11),
                 rr * (xf._22 < 0 ? -xf._22 : xf._22));
}

}  // namespace mf
