#include "ui/Renderer/PaintPass.h"
#include "ui/Renderer/Drawing.h"
#include "ui/Renderer/Geometry.h"
#include "ui/GlassShader.h"
#include "ui/Material.h"

namespace mf {
using namespace drawing;

void Renderer::PaintPass::DrawCollapsed() {
  // ================= 收起态：圆角块 + 3×3 内容微预览 =================
  // B4j（2026-10-15，用户确认方案 A）：块边长 = 桌面图标格口（不再固定 96 DIP）。
  //   微预览数值按**块宽的比例**缩放（96 DIP 时与 UI-v3 §1 逐值相等）：
  //     微图标 24 = 块/4；间距 4 = 块/24；内边距 8 = 块/12。
  //   这样 96/120/144 任何格口下 3×24+2×4+2×8 = 块宽 的配平关系恒成立。
  const RECT iconRect = in.layout.icon;
  // ---- B4k 修正（用户实测"怎么变圆形了"）----
  //   圆角半径改为**随块宽比例**（块/4）：96 DIP 块时 = 24 DIP（与旧契约逐值一致）；
  //   48 DIP 块时 = 12 DIP。原实现固定 24 DIP，块缩到 48 后半径 = 半边长 → 视觉变圆。
  //   现在无论块多大都是与原来同比例的**圆角方形**。
  const float tileWpx = (float)(iconRect.right - iconRect.left);
  const float collapsedRadius = tileWpx / 4.0f;
  const D2D1_ROUNDED_RECT tile = RoundedLocal(iconRect, origin, collapsedRadius);
  const bool appleTile = (in.glassStyle == RenderInput::GlassStyle::AppleFolder);
  const bool sampleTile = (in.glassStyle == RenderInput::GlassStyle::Sample);
  ComPtr<ID2D1PathGeometry> tilePath;
  if (appleTile && owner.impl_->d2d) {
    tilePath = MakeSquirclePath(owner.impl_->d2d.Get(), tile.rect, collapsedRadius);
  }
  auto fillTile = [&](ID2D1Brush* b) {
    if (tilePath) {
      rt->FillGeometry(tilePath.Get(), b);
    } else {
      rt->FillRoundedRectangle(tile, b);
    }
  };
  auto strokeTile = [&](ID2D1Brush* b, float w) {
    if (tilePath) {
      rt->DrawGeometry(tilePath.Get(), b, w);
    } else {
      rt->DrawRoundedRectangle(tile, b, w);
    }
  };

  // ---- D66（2026-10-22）：收起块改走**同一套玻璃合成** ----
  //   用户实测（截图）：「展开是透明玻璃，收起后整块变成不透明、变黑」。
  //   根因：收起端此前画的是**另一套材质** —— 预热的 blur 背板 + Rgba(16,17,22,.24→.10)
  //   深色渐变 + 0.07 白纱 + 1px 描边 + specular；而面板画的是 ComposeGlass
  //   （透镜/色散/镜面环/贴轮廓内阴影）。两者在 `p≥0.999` 切到静止路径的那一帧**整体互换**
  //   ⇒ 「由透变不透」。这是**端点的材质差**，插值救不了（D65 统一了"框"，没统一"材质"）。
  //   修法：块也走 ComposeGlass，只把 spec 换成**块自己的**矩形与圆角（同一函数、同一令牌）。
  //   ⚠ 熔断：ComposeGlass 失败（分配失败）⇒ `tilePlateDrawn` 保持 false，自然退回下面旧叠层。
  const float tileHpx = (float)(iconRect.bottom - iconRect.top);
  bool tilePlateDrawn = in.noGlassBody;   // G4：同上
  //   ⚠ 不能只在 `in.backdrop.valid()` 时才画：**产品当前不给背板**（D63），
  //     面板走的是 ComposeGlass 的「中性基底 + alpha 让桌面透上来」路径。
  //     若这里要求必须有背板，收起块在生产环境里永远拿不到玻璃 ⇒ 又退回旧叠层（"灰块"）。
  //     ComposeGlass 自己会处理空背板（`hasBg=false` ⇒ 中性基底），所以直接调即可。
  //   ⚠ 形变期（`hasFill`，只有展开方向 p≤0.02 的收起趟会走到）也要画：
  //     否则"静止收起态是玻璃、展开头两帧是旧深色瓦片" ⇒ 由透变黑又出现在**起点**。
  //     画法不同：形变期按当前变换（fillXf 把块映射到窗口）缩放，
  //     静止态按 Identity 1:1 落位（贴图必须与桌面像素对齐）。
  {
    const int tw = (int)std::lround(tileWpx);
    const int th = (int)std::lround(tileHpx);
    if (!in.noGlassBody && tw > 8 && th > 8) {
      const uint32_t stamp = BackdropStamp(in.backdrop);
      const bool sameScreen = owner.impl_->plateTileScreen.left == iconRect.left &&
                              owner.impl_->plateTileScreen.top == iconRect.top &&
                              owner.impl_->plateTileScreen.right == iconRect.right &&
                              owner.impl_->plateTileScreen.bottom == iconRect.bottom;
      const bool contentChanged = (in.backdropSeq != 0)
                                      ? (owner.impl_->plateTileSeq != in.backdropSeq)
                                      : (owner.impl_->plateTileStamp != stamp);
      const bool rebuild = !owner.impl_->plateTileBmp || owner.impl_->plateTileW != tw ||
                           owner.impl_->plateTileH != th ||
                           std::fabs(owner.impl_->plateTileRadius - collapsedRadius) > 0.25f ||
                           std::fabs(owner.impl_->plateTileStrength - in.glassStrength) > 1.0e-4f ||
                           std::fabs(owner.impl_->plateTileBlur - in.backdropBlur) > 1.0e-4f ||
                           std::fabs(owner.impl_->plateTileOpacity - in.glassOpacity) > 1.0e-4f ||
                           std::fabs(owner.impl_->plateTileVeil - in.veilStrength) > 1.0e-4f ||
                           contentChanged || !sameScreen;
      if (rebuild) {
        PlateSpec spec;
        spec.w = tw;
        spec.h = th;
        spec.panelScreen = iconRect;   // 块自己在屏幕上的矩形（采样对齐）
        spec.radiusPx = collapsedRadius;
        spec.scale = scale;
        spec.look = LookForInput(in);
        spec.opacity = in.glassOpacity;
        std::vector<uint8_t> px;
        if (ComposeGlass(in.backdrop, spec, &px)) {
          const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
          ComPtr<ID2D1Bitmap> bmp;
          if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)tw, (UINT32)th), px.data(),
                                         (UINT32)tw * 4, props, bmp.GetAddressOf()))) {
            owner.impl_->plateTileBmp = bmp;
            owner.impl_->plateTileW = tw;
            owner.impl_->plateTileH = th;
            owner.impl_->plateTileRadius = collapsedRadius;
            owner.impl_->plateTileStrength = in.glassStrength;
            owner.impl_->plateTileBlur = in.backdropBlur;
            owner.impl_->plateTileOpacity = in.glassOpacity;
            owner.impl_->plateTileVeil = in.veilStrength;
            owner.impl_->plateTileStamp = stamp;
            owner.impl_->plateTileSeq = in.backdropSeq;
            owner.impl_->plateTileScreen = iconRect;
          }
        }
      }
      if (owner.impl_->plateTileBmp) {
        // 贴图自带 squircle 掩码（轮廓外 alpha=0）⇒ 不需要裁剪层
        // ---- D67（2026-10-23）：收起态**不走 fillXf** ----
        //   旧条件只有 `hasFill`，于是收起末段（expanded_ 已是 false ⇒ in.collapsed=true，
        //   但窗口还在生长 ⇒ hasFill=1）会把块贴图按"面板→窗口"的变换画下去：
        //   贴图被压/错位、圆角被窗口裁掉 ⇒ 实测顶边内缩 i1 从 9 掉到 2（方角）。
        //   收起态的正确画法恒等于静止态（1:1 屏幕落位），与窗口是否在生长无关。
        if (hasFill && !in.collapsed) {
          // 形变期：跟随 fillXf（块映射到当前窗口）。缩放量 ≤2%（只在 p≤0.02 出现），
          //   玻璃是中性基底 + 圆角掩码，缩放不会产生"壁纸放大"那类错误。
          rt->DrawBitmap(owner.impl_->plateTileBmp.Get(), tile.rect, 1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
          rt->SetTransform(D2D1::Matrix3x2F::Identity());
          rt->DrawBitmap(owner.impl_->plateTileBmp.Get(), tile.rect, 1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
          rt->SetTransform(fillXf);
        }
        tilePlateDrawn = true;
      }
    }
  }
  // 收起态也用同一张预热背板（屏幕对齐）：否则小窗是透明块、大窗是模糊玻璃 ⇒ 材质不统一。
  //   只在静止收起态画（形变期由 fillXf 缩放，背板必须保持屏幕锚定，另见 B7a-2 B）。
  //   ⚠ D66：玻璃贴图已经画出来时**跳过**这一层 —— 否则"贴图 + 原背板"叠两次（画面发白）。
  if (!tilePlateDrawn && !hasFill && in.backdrop.valid()) {
    ComPtr<ID2D1RoundedRectangleGeometry> geo;
    ID2D1Geometry* clipGeo = tilePath ? (ID2D1Geometry*)tilePath.Get() : nullptr;
    if (!clipGeo && owner.impl_->d2d &&
        SUCCEEDED(owner.impl_->d2d->CreateRoundedRectangleGeometry(tile, geo.GetAddressOf()))) {
      clipGeo = geo.Get();
    }
    if (clipGeo) {
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      DrawBackdropBitmap(rt, in.backdrop, origin, clipGeo);
      rt->SetTransform(fillXf);
    }
  }
  // ---- 2026-10-22：收起态也走样板的 specular 镜面层（tile 半径 = 块宽/4）----
  if (sampleTile && !tilePlateDrawn) {
    const int tw = (int)std::lround(tile.rect.right - tile.rect.left);
    const int th = (int)std::lround(tile.rect.bottom - tile.rect.top);
    if (tw > 0 && th > 0) {
      if (!owner.impl_->specularTileBmp || owner.impl_->specularTileW != tw ||
          owner.impl_->specularTileH != th ||
          std::fabs(owner.impl_->specularTileRadius - collapsedRadius) > 0.5f) {
        std::vector<uint8_t> buf;
        if (BuildSpecularImage(tw, th, collapsedRadius, &buf)) {
          const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_STRAIGHT));
          ComPtr<ID2D1Bitmap> bmp;
          if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU((UINT32)tw, (UINT32)th), buf.data(),
                                         (UINT32)tw * 4, props, bmp.GetAddressOf()))) {
            owner.impl_->specularTileBmp = bmp;
            owner.impl_->specularTileW = tw;
            owner.impl_->specularTileH = th;
            owner.impl_->specularTileRadius = collapsedRadius;
          }
        }
      }
      if (owner.impl_->specularTileBmp) {
        ComPtr<ID2D1RoundedRectangleGeometry> sgeo;
        if (owner.impl_->d2d &&
            SUCCEEDED(owner.impl_->d2d->CreateRoundedRectangleGeometry(tile, sgeo.GetAddressOf()))) {
          ComPtr<ID2D1Layer> slayer;
          if (SUCCEEDED(rt->CreateLayer(nullptr, slayer.GetAddressOf()))) {
            rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), sgeo.Get()), slayer.Get());
            rt->DrawBitmap(owner.impl_->specularTileBmp.Get(), tile.rect, 0.80f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt->PopLayer();
          }
        }
      }
    }
  }
  // 病一（KI-116）：块容器（块∪标签的圆角矩形）与面板容器**矩形不同** ⇒ 放大帧里两条轮廓
  //   同时可见（"双层圆角描边"，6× 放大图可复核）。当时的修法是"形变期收起趟**什么都不画**"。
  // 病二（KI-124 · 复检实测抓出）：**什么都不画**又过头了 —— 面板趟权重为 0 的那一段
  //   （p ∈ (0.02, 0.15)）整帧**没有容器**：实测 edgeMin=0、不透明像素 4431→1611，
  //   到 p=0.20 才弹回 26742 ⇒ 观感"玻璃闪一下没了"。
  // ---- KI-177（D56 · D55 复检整改）：两趟复合与"容器归属"开关**已整体删除** ----
  //   D55 独立复检实测：那两个开关只在两趟路径被读取，而产品恒走单趟路径 ⇒ **不可达**；
  //   唯一走到它的探针段只有"12 张帧落盘"一条断言（见 known-issues §49 KI-177）。
  //   删除后本处恒为"画自己的收起态容器"，与删除前的**产品行为逐字节一致**
  //   （原实现里那个字段在产品路径上恒为默认 false），证据见 D56 的"画面不变"对照。
  // ---- D66：玻璃贴图已画 ⇒ 旧的"深色渐变 + 白纱 + 描边"整体跳过 ----
  //   为什么必须整段跳过（不是"调小一点"）：那三层是"没有玻璃时"的近似材质，
  //   叠在真玻璃上会把它压暗（用户看到的"变黑"正是这层 Rgba(16,17,22,.24) 渐变）。
  if (!tilePlateDrawn) {
    {
      D2D1_GRADIENT_STOP stops[2]{};
      stops[0].position = 0.0f;
      stops[0].color = sampleTile ? Rgba(16, 17, 22, 0.24f) : Rgba(16, 17, 22, 0.30f);
      stops[1].position = 1.0f;
      stops[1].color = sampleTile ? Rgba(16, 17, 22, 0.10f) : Rgba(16, 17, 22, 0.16f);
      ComPtr<ID2D1GradientStopCollection> coll;
      if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, coll.GetAddressOf()))) {
        ComPtr<ID2D1LinearGradientBrush> lg;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp{};
        lp.startPoint = D2D1::Point2F(tile.rect.left, tile.rect.top);
        lp.endPoint = D2D1::Point2F(tile.rect.right, tile.rect.bottom);
        if (SUCCEEDED(rt->CreateLinearGradientBrush(lp, coll.Get(), lg.GetAddressOf()))) {
          fillTile(lg.Get());
        }
      }
    }
    brush->SetColor(Rgba(255, 255, 255, 0.07f));
    fillTile(brush.Get());
    if (appleTile) {
      // 与面板同一条方向性边光（左上亮、右下弱），小窗/大窗材质统一
      D2D1_GRADIENT_STOP rs[3]{};
      rs[0].position = 0.0f;
      rs[0].color = Rgba(255, 255, 255, 0.55f);
      rs[1].position = 0.45f;
      rs[1].color = Rgba(255, 255, 255, 0.20f);
      rs[2].position = 1.0f;
      rs[2].color = Rgba(255, 255, 255, 0.08f);
      ComPtr<ID2D1GradientStopCollection> rc;
      if (SUCCEEDED(rt->CreateGradientStopCollection(rs, 3, rc.GetAddressOf()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES rp{};
        rp.startPoint = D2D1::Point2F(tile.rect.left, tile.rect.top);
        rp.endPoint = D2D1::Point2F(tile.rect.right, tile.rect.bottom);
        ComPtr<ID2D1LinearGradientBrush> rb;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(rp, rc.Get(), rb.GetAddressOf()))) {
          strokeTile(rb.Get(), 1.25f);
        }
      }
    } else {
      brush->SetColor(Rgba(255, 255, 255, 0.34f));
      strokeTile(brush.Get(), 1.0f);
    }
    if (sampleTile) {
      // 样板 tile 的内阴影：顶 .60 / 底 .28（与面板同一组 token）
      D2D1_ROUNDED_RECT inner = tile;
      inner.rect = D2D1::RectF(tile.rect.left + 1.0f, tile.rect.top + 1.0f,
                               tile.rect.right - 1.0f, tile.rect.bottom - 1.0f);
      inner.radiusX = std::max(0.0f, tile.radiusX - 1.0f);
      inner.radiusY = std::max(0.0f, tile.radiusY - 1.0f);
      D2D1_GRADIENT_STOP hs[2]{};
      hs[0].position = 0.0f;   // 顶
      hs[0].color = Rgba(255, 255, 255, 0.60f);
      hs[1].position = 1.0f;   // 向下 2px 消失
      hs[1].color = Rgba(255, 255, 255, 0.0f);
      ComPtr<ID2D1GradientStopCollection> hc;
      if (SUCCEEDED(rt->CreateGradientStopCollection(hs, 2, hc.GetAddressOf()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES hp{};
        hp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.top);
        hp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.top + 2.0f);
        ComPtr<ID2D1LinearGradientBrush> hb;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(hp, hc.Get(), hb.GetAddressOf()))) {
          rt->DrawRoundedRectangle(inner, hb.Get(), 1.0f);
        }
      }
      D2D1_GRADIENT_STOP bs[2]{};
      bs[0].position = 0.0f;   // 底
      bs[0].color = Rgba(0, 0, 0, 0.28f);
      bs[1].position = 1.0f;
      bs[1].color = Rgba(0, 0, 0, 0.0f);
      ComPtr<ID2D1GradientStopCollection> bc;
      if (SUCCEEDED(rt->CreateGradientStopCollection(bs, 2, bc.GetAddressOf()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES bp{};
        bp.startPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom);
        bp.endPoint = D2D1::Point2F(inner.rect.left, inner.rect.bottom - 2.0f);
        ComPtr<ID2D1LinearGradientBrush> bb;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(bp, bc.Get(), bb.GetAddressOf()))) {
          rt->DrawRoundedRectangle(inner, bb.Get(), 1.5f);
        }
      }
    }
  }
  // 审计：收起态容器**实际画下去**的几何（局部 tile 经当前 fillXf 映射到 viewport）
  //   ⚠ 必须**无条件**执行：D66 起"玻璃贴图路径"会跳过上面整段旧叠层，
  //     若把审计也一起跳过，`morphContainerAuditForTest()` 在收起态就恒为 invalid ⇒
  //     探针读到空值（"钩子读不到"会被误当成"容器没画"，KI-102 同族的假信号）。
  {
    const float cx0 = tile.rect.left * fillXf._11 + tile.rect.top * fillXf._21 + fillXf._31;
    const float cy0 = tile.rect.left * fillXf._12 + tile.rect.top * fillXf._22 + fillXf._32;
    const float cx1 = tile.rect.right * fillXf._11 + tile.rect.bottom * fillXf._21 + fillXf._31;
    const float cy1 = tile.rect.right * fillXf._12 + tile.rect.bottom * fillXf._22 + fillXf._32;
    owner.AuditContainer(cx0, cy0, cx1, cy1,
                   collapsedRadius * (fillXf._11 < 0 ? -fillXf._11 : fillXf._11),
                   collapsedRadius * (fillXf._22 < 0 ? -fillXf._22 : fillXf._22));
  }

  // 内容（3×3 微预览 + 标签）用 contentXf：Fill 时 == fillXf（与改动前逐字节一致），
  //   Contain/Cover 时是等比+居中的变换（KI-128）。
  rt->SetTransform(hasFill ? contentXf : fillXf);
  const float tileH = (float)(iconRect.bottom - iconRect.top);
  const float micro = tileWpx / 4.0f;
  const float mgap = tileWpx / 24.0f;
  const float mpad = tileWpx / 12.0f;
  const int n = (int)in.items.size();
  // ---- KI-266（2026-10-30）：0 条目的收起态**必须**有内容 --------------------
  //   实测（桌面实拍 B1-shot-01-collapsed.png）：新建的空文件夹在桌面上是一块**空玻璃**
  //   —— 没有图标、没有九宫格，颜色还随壁纸走（深壁纸=黑块 / 浅壁纸=白块），
  //   用户第一眼认不出这是什么；而"新建文件夹"天然是空的，这是最常见的首次体验。
  //   处置：画 9 个空位，几何与下面的真实微预览**完全同一套**（micro/mgap/mpad），
  //   占位样式也沿用 GetIcon 失败时的那个（0.14 白 + 4 DIP 圆角），不新造视觉语言。
  if (n == 0) {
    for (int i = 0; i < 9; ++i) {
      const int col = i % 3, row = i / 3;
      const float mx = (float)(iconRect.left - origin.left) + mpad + col * (micro + mgap);
      const float my = (float)(iconRect.top - origin.top) +
                       (tileH - (3.0f * micro + 2.0f * mgap)) / 2.0f + row * (micro + mgap);
      // 0.22 而不是图标兜底的 0.14：实拍（深色壁纸 + 深色玻璃）下 0.14 几乎看不见
      //   —— 兜底方块上面通常还压着图标/文字，空位则是**唯一的**内容，必须自成形状。
      brush->SetColor(Rgba(255, 255, 255, 0.22f));
      rt->FillRoundedRectangle(
          D2D1::RoundedRect(RectF(mx, my, mx + micro, my + micro), 4.0f * scale, 4.0f * scale),
          brush.Get());
      ++owner.impl_->emptySlotDraws;   // KI-266：接线层证据（本帧真画了几个）
    }
  }
  const int previewCount = n > 9 ? 8 : n;
  const float gridTop = (float)(iconRect.top - origin.top) +
                        (tileH - (3.0f * micro + 2.0f * mgap)) / 2.0f;
  for (int i = 0; i < previewCount; ++i) {
    const int col = i % 3, row = i / 3;
    const float mx = (float)(iconRect.left - origin.left) + mpad + col * (micro + mgap);
    // 纵向居中：格口横纵不等时（本机 95×128），微预览在块内垂直居中而不是顶置
    const float my = gridTop + row * (micro + mgap);
    ComPtr<ID2D1Bitmap> bmp = GetIcon(in.items[(size_t)i].iconPng);
    if (bmp) {
      rt->DrawBitmap(bmp.Get(), RectF(mx, my, mx + micro, my + micro), 1.0f,
                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
      brush->SetColor(Rgba(255, 255, 255, 0.14f));
      rt->FillRoundedRectangle(
          D2D1::RoundedRect(RectF(mx, my, mx + micro, my + micro), 4.0f * scale, 4.0f * scale),
          brush.Get());
    }
  }
  // `9+` 角标（设计-v4 §3：第 10 项起显示；空/少量项不显示）
  if (n > 9) {
    const float offset = 2.0f * (micro + mgap) + micro * 0.5f;
    const float bx = (float)(iconRect.left - origin.left) + mpad + offset;
    const float by = gridTop + offset;
    const float br = 9.0f * scale;
    const float fit = (std::min)(1.0f, micro / (2.0f * br + 1.0f));
    const auto tileTransform = hasFill ? contentXf : fillXf;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(fit, fit, D2D1::Point2F(bx, by)) * tileTransform);
    // ---- D66（2026-10-22）：角标底盘改为**高不透明白** ----
    //   块从"深色瓦片"变成"亮玻璃"之后，原来的 0.34 白盘在亮玻璃上几乎看不见
    //   （--test-render 当场抓到：角标区 109 vs 对照区 101，只差 8 灰阶，正好卡在阈值上）。
    //   设计语言不变（白盘 + 深字），但把底盘加到 0.92、并补一圈极淡暗边 ——
    //   这样在"浅色玻璃"与"深色壁纸"两种底上都有明确边界。
    const D2D1_ELLIPSE badge = D2D1::Ellipse(D2D1::Point2F(bx, by), br, br);
    brush->SetColor(Rgba(255, 255, 255, 0.92f));
    rt->FillEllipse(badge, brush.Get());
    brush->SetColor(Rgba(0, 0, 0, 0.16f));
    rt->DrawEllipse(badge, brush.Get(), 1.0f);
    brush->SetColor(Rgba(0x1C, 0x1C, 0x1E, 1.0f));
    const wchar_t* t = L"9+";
    rt->DrawText(t, 2, owner.impl_->badgeFormat.Get(),
                 RectF(bx - br, by - br + 0.5f * scale, bx + br, by + br + 0.5f * scale),
                 brush.Get());
    rt->SetTransform(tileTransform);
  }

  // ---- B7b-4a（2026-10-28）：收起态的**外投影** ----
  //   必须画在标签**之前**：投影是"盖在外面的暗色"，若画在标签之后会把白色标签字压暗
  //   （实测观感 = 名字发灰）。块下那条标签本来就落在投影环带里，正好借它当背景。
  if (in.shadowMarginPx > 0 && owner.impl_->auditRectValid && !shadowDrawn) {
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    DrawOuterShadow(rt, brush.Get(),
                    RectF(owner.impl_->auditRect[0], owner.impl_->auditRect[1], owner.impl_->auditRect[2],
                          owner.impl_->auditRect[3]),
                    owner.impl_->auditRect[4], owner.impl_->auditRect[5], (float)in.shadowMarginPx);
    shadowDrawn = true;
  }

  // ---- B4k：收起态标签（块下自定义名，观感对齐桌面图标标签）----
  //   白字 + 深色 1px 投影（桌面图标标签 = 白字黑影，深浅壁纸都可读）；
  //   矩形来自 LayoutEngine（labelRect，块下方居中），标签区**不参与命中**（仅显示）。
  if (in.label.empty()) {
    // 无标签：不画（渲染器不负责命中语义，空串 = 关闭标签）
  } else {
    const float lx = (float)(in.layout.labelRect.left - origin.left);
    const float ly = (float)(in.layout.labelRect.top - origin.top);
    const float lw = (float)(in.layout.labelRect.right - in.layout.labelRect.left);
    const float lh = (float)(in.layout.labelRect.bottom - in.layout.labelRect.top);
    // ---- D25：超长名字用**末尾省略号**（用户选定），与面板条目名同一套做法 ----
    //   旧实现直接 DrawText：超长名字会被硬裁（半个字）或溢出矩形。
    //   这里改用 CreateTextLayout + SetTrimming/EllipsisTrimmingSign，
    //   与上方"条目名两行末尾截断（D5）"完全同族，不另发明机制。
    // ---- B7c 热点②：块下标签同样走缓存（kind=1；无行距覆盖 ⇒ spacing=0）----
    // 借用缓存里的 layout（不接管所有权：缓存自己持有，本函数只在本帧读它）
    IDWriteTextLayout* labelLayout = owner.CachedNameLayout(in.label, 1, lw, lh, 0.0f);
    const bool haveLayout = (labelLayout != nullptr);
    // 1px 深色投影（offset 1px×scale）——与桌面标签同思路
    brush->SetColor(Rgba(0, 0, 0, 0.85f));
    const float o = 1.0f * scale;
    if (haveLayout) {
      rt->DrawTextLayout(D2D1::Point2F(lx - o, ly - o), labelLayout, brush.Get());
    } else {
      rt->DrawText(in.label.c_str(), (UINT32)in.label.size(), owner.impl_->labelFormat.Get(),
                   RectF(lx - o, ly - o, lx + lw + o, ly + lh + o), brush.Get());
    }
    // 主字（白，不透明）
    brush->SetColor(Rgba(255, 255, 255, 1.0f));
    if (haveLayout) {
      rt->DrawTextLayout(D2D1::Point2F(lx, ly), labelLayout, brush.Get());
    } else {
      rt->DrawText(in.label.c_str(), (UINT32)in.label.size(), owner.impl_->labelFormat.Get(),
                   RectF(lx, ly, lx + lw, ly + lh), brush.Get());
    }
  }
}

}  // namespace mf
