#include "ui/Renderer/Impl.h"
#include "common/Log.h"
#include "common/Util.h"

namespace mf {
// ---- 2026-11-01（KI-282）：图标缓存与失败冷却表的**容量上限** ----
//   修前只在 DPI 换档 / Shutdown 清空 ⇒ 长时间浏览多个文件夹时条目无界累积：
//   120dpi 下每张 ≈36KB（2× 绘制尺寸，见 getIcon 的说明），3000 项 ≈100MB，
//   直接击穿 A4 的 40MB 工作集预算（同文件的 `textLayoutCache` 早有 512 上限作对照）。
//   取舍：用"上限 + 整体清空"而不是 LRU —— 清空的实际代价只是当前可见的 9~20 张重解码
//   （一次几十毫秒），而 LRU 要额外维护双向链表 + 迭代器，在"单文件夹几十项"的场景不划算。
constexpr size_t kMaxIconCacheEntries = 512;
constexpr size_t kMaxIconFailEntries = 512;


// ---- 2026-11-03（KI-289）：图标解码 + 缓存（**唯一实现**）----
//   为什么从 RenderPass 的局部 lambda 提出来：动画开始前要做**预热**（见 PrewarmIcons），
//   预热走的是同一条解码/缓存/失败冷却路径。两处各写一份必然分叉（KI-102 家族）。
//   `renderTarget` 只为 `CreateBitmapFromWicBitmap` 服务（位图不依赖它存活，见 cachedW 处的实测结论）。
ComPtr<ID2D1Bitmap> Renderer::Impl::GetIconCached(ID2D1RenderTarget* renderTarget, float scale,
                                                   const std::wstring& path) {
  if (!renderTarget || path.empty()) return nullptr;
  auto found = iconCache.find(path);
  if (found != iconCache.end()) return found->second;
  // 2026-10-28（P0-2）：失败过的图标在冷却期内**直接返回**（不重解码、不重复打日志）。
  //   冷却 3s：图标文件可能被临时锁住，或刚被重新生成 —— 永久拉黑会让它一直不显示。
  const uint64_t nowTick = GetTickCount64();
  {
    auto bad = iconFailRetryAt.find(path);
    if (bad != iconFailRetryAt.end() && nowTick < bad->second) return nullptr;
  }
  ComPtr<IWICBitmapDecoder> dec;
  const HRESULT h1 = wic->CreateDecoderFromFilename(
      path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.GetAddressOf());
  if (FAILED(h1)) {
    // 只在**首次失败**时打一条（冷却到期后的重试失败再打一条，用于"图标一直不出现"的排障）
    Log::Warn(L"Renderer: 图标解码失败(decoder) " + HrText(h1) + L" — " + path +
              L"（3s 内不再重试）");
    if (iconFailRetryAt.size() >= kMaxIconFailEntries) iconFailRetryAt.clear();
    iconFailRetryAt[path] = nowTick + 3000;
    return nullptr;
  }
  ComPtr<IWICBitmapFrameDecode> frame;
  const HRESULT h2 = dec->GetFrame(0, frame.GetAddressOf());
  ComPtr<IWICFormatConverter> conv;
  const HRESULT h3 = SUCCEEDED(h2) ? wic->CreateFormatConverter(conv.GetAddressOf()) : h2;
  const HRESULT h4 = SUCCEEDED(h3)
                         ? conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                            WICBitmapDitherTypeNone, nullptr, 0.0,
                                            WICBitmapPaletteTypeCustom)
                         : h3;
  // ---- A4 / KI-198（2026-10-28）：**按绘制尺寸解码**，别把整张 256² 搬进内存 ----
  //   实测背景：3 文件夹 × 30 项、图标位图约 **10.9MB**（≈124KB/项）⇒ 工作集 43.4MB 超 40MB 预算。
  //   根因：源 PNG 常是 256×256（`IconService` 请求 2× 尺寸 + 外壳 jumbo 图标），
  //   而**画面上永远是 `iconPx`（48 DIP × dpi/96，120dpi 下 = 60px）** ——
  //   256²×4 = 262KB 与 60²×4 = 14KB 相差 18 倍。
  //   为什么这样缩不改变观感：`DrawBitmap` 本来就是 1:1 贴（静止面板），形变期的映射
  //   只会把图标画得**更小**（MB.s < 1 / 微预览 = iconPx/4）⇒ 解码期缩放没有可见损失。
  //   Fant 插值比 Linear 略慢但只在解码时跑一次（每图标一次，冷启动 +几十微秒）。
  //   ⚠ 上限取 **2× 绘制尺寸**（不是 1×）：1× 时图标边缘的抗锯齿像素会明显变少，
  //     `--test-widget` 的 D48（"形变末帧文字相对图标的位置"用**饱和像素质心**量）
  //     实测从 0.5px 漂到 **1.61px** 而报红 —— 几何没变，是**测量**对被采样分辨率敏感。
  //     2× 与 `IconService` 请求的尺寸（`DipToPx(48)*2`）同一口径，也保住视网膜级的边。
  const int iconPxTarget = 2 * (int)std::lround((float)kIconDip * scale);
  ComPtr<IWICBitmapScaler> scaler;
  ComPtr<IWICBitmapSource> src;
  if (SUCCEEDED(h4) && iconPxTarget > 0 &&
      SUCCEEDED(wic->CreateBitmapScaler(scaler.GetAddressOf())) &&
      SUCCEEDED(scaler->Initialize(conv.Get(), (UINT)iconPxTarget, (UINT)iconPxTarget,
                                   WICBitmapInterpolationModeFant))) {
    src = scaler;
  } else if (SUCCEEDED(h4)) {
    src = conv;   // 缩放器不可用 ⇒ 退化为原尺寸（宁可用内存换"图标能显示"）
  }
  ComPtr<ID2D1Bitmap> b;
  const HRESULT h5 = (SUCCEEDED(h4) && src)
                         ? renderTarget->CreateBitmapFromWicBitmap(src.Get(), nullptr, b.GetAddressOf())
                         : h4;
  if (FAILED(h5) || !b) {
    Log::Warn(L"Renderer: 图标解码失败(frame/convert/d2dbmp) GetFrame=" + HrText(h2) +
              L" conv=" + HrText(h3) + L" init=" + HrText(h4) + L" d2dbmp=" + HrText(h5) +
              L" — " + path + L"（3s 内不再重试）");
    if (iconFailRetryAt.size() >= kMaxIconFailEntries) iconFailRetryAt.clear();
    iconFailRetryAt[path] = nowTick + 3000;
    return nullptr;
  }
  // 2026-12-29：解码时一次性扫描有效非透明像素包围盒（供收起态 3×3 图标视觉尺寸归一化）
  D2D1_RECT_F normBounds = D2D1::RectF(0.0f, 0.0f, 1.0f, 1.0f);
  UINT bw = 0, bh = 0;
  if (src && SUCCEEDED(src->GetSize(&bw, &bh)) && bw >= 4 && bh >= 4 && bw <= 512 && bh <= 512) {
    std::vector<uint8_t> pixels((size_t)bw * (size_t)bh * 4u, 0);
    if (SUCCEEDED(src->CopyPixels(nullptr, bw * 4u, (UINT)pixels.size(), pixels.data()))) {
      UINT minX = bw, minY = bh, maxX = 0, maxY = 0;
      for (UINT y = 0; y < bh; ++y) {
        const uint8_t* row = pixels.data() + (size_t)y * (size_t)bw * 4u;
        for (UINT x = 0; x < bw; ++x) {
          if (row[x * 4u + 3u] > 16u) {
            if (x < minX) minX = x;
            if (x > maxX) maxX = x;
            if (y < minY) minY = y;
            if (y > maxY) maxY = y;
          }
        }
      }
      if (maxX > minX + 1u && maxY > minY + 1u) {
        normBounds = D2D1::RectF((float)minX / (float)bw, (float)minY / (float)bh,
                                 (float)(maxX + 1u) / (float)bw, (float)(maxY + 1u) / (float)bh);
      }
    }
  }
  // 2026-11-01（KI-282）：上限守卫（理由见 kMaxIconCacheEntries 的注释）
  if (iconCache.size() >= kMaxIconCacheEntries) {
    iconCache.clear();
    iconBoundsCache.clear();
  }
  iconCache.emplace(path, b);
  iconBoundsCache[path] = normBounds;
  // 成功 ⇒ 清掉冷却记录（图标被重新生成的情况）
  iconFailRetryAt.erase(path);
  return b;
}

// ---- 2026-11-03（KI-289）：图标预热（见 Renderer.h 的说明）----
int Renderer::PrewarmIcons(const std::vector<std::wstring>& paths, float dpiScale) {
  if (!impl_ || !impl_->rt || paths.empty() || dpiScale <= 0.0f) return 0;
  int decoded = 0;
  for (const auto& p : paths) {
    if (p.empty()) continue;
    // 已缓存的不重复解码（这是"第二次展开几乎零成本"的原因）
    if (impl_->iconCache.find(p) != impl_->iconCache.end()) continue;
    if (impl_->GetIconCached(impl_->rt.Get(), dpiScale, p)) ++decoded;
  }
  return decoded;
}

int Renderer::iconCacheSizeForTest() const {
  return impl_ ? (int)impl_->iconCache.size() : 0;
}

// ---- B7c 热点②（2026-10-20）：条目名/块下标签的 `IDWriteTextLayout` 复用 ----
// 为什么（实测口径）：形变期每帧对 9 个条目各建一次 layout + 一次 trimming sign，
//   而这两者的**构造参数在整段动画里是常量**（宽高/行距只依赖 layout 与 DPI）。
//   ⇒ 40+ 帧 × 9 条目 × 2 个 COM 对象 = 每段动画上千次分配，全部可省。
// 语义等价性：layout 是**不可变的排版结果**，绘制位置由 `DrawTextLayout(pt, ...)` 传入 ⇒
//   复用同一个 layout 画在不同位置，与每帧新建一个**逐像素相同**（见门禁与端点比对）。
// 失效：只允许在"格式档变化"处整体 clear（见 RenderPass 里 cachedFormatScale 分支）——
//   那正是四个 IDWriteTextFormat 被 Reset 的地方；layout 持有它们，漏清就会停在旧字号。
//
// kind：0 = 条目名（nameFormat，带行距覆盖）· 1 = 块下标签（labelFormat，无行距覆盖）
//       2 = 气泡（bubbleFormat，单行 NO_WRAP；见 B7b-3b/3c）
// spacingPx：行距（≤0 表示不覆盖）；w/h：布局可用宽高（像素）
IDWriteTextLayout* Renderer::CachedNameLayout(const std::wstring& text, int kind,
                                             float w, float h, float spacingPx) {
  if (!impl_ || !impl_->dwrite || text.empty()) return nullptr;
  Impl::TextLayoutKey key;
  key.text = text;
  key.kind = kind;
  // ⚠ 取整而不是按 float 做键：浮点抖动（nameW 在形变期由 layout 决定、理论恒定）
  //   会产生大量几乎相同的键 ⇒ 缓存永不命中，等于没做。1px 内的差异不改变排版。
  key.w = (int)std::lround(w);
  key.h = (int)std::lround(h);
  key.spacing = (int)std::lround(spacingPx);

  auto found = impl_->textLayoutCache.find(key);
  if (found != impl_->textLayoutCache.end()) return found->second.Get();

  IDWriteTextFormat* fmt = (kind == 1) ? impl_->labelFormat.Get()
                                        : (kind == 2 ? impl_->bubbleFormat.Get()
                                                     : impl_->nameFormat.Get());
  if (!fmt) return nullptr;
  ComPtr<IDWriteTextLayout> lay;
  if (FAILED(impl_->dwrite->CreateTextLayout(text.c_str(), (UINT32)text.size(), fmt, w, h,
                                             lay.GetAddressOf()))) {
    return nullptr;   // 失败**不缓存**：下帧可能已具备条件（与 getIcon 的失败处理一致）
  }
  if (spacingPx > 0.0f) {
    // ⚠ D48：这一句原先**只在静止路径有**，是文字纵向跳 5px 的直接原因。
    //   形变路径与静止路径必须用**同一组**行距参数 —— 现由本函数单一实现，天然不会分叉。
    lay->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacingPx, spacingPx * 0.8f);
  }
  ComPtr<IDWriteInlineObject> ell;
  if (SUCCEEDED(impl_->dwrite->CreateEllipsisTrimmingSign(fmt, ell.GetAddressOf()))) {
    DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    lay->SetTrimming(&tr, ell.Get());
  }
  // 上限防御：文本缓存的键含文本内容，极端情况下（大量不同条目名 × 多档 DPI）会积累。
  //   512 远超实际（9 条目 × 若干档），超过就整批丢弃 —— 宁可少命中，不许无界增长。
  if (impl_->textLayoutCache.size() > 512) impl_->textLayoutCache.clear();
  IDWriteTextLayout* raw = lay.Get();
  // 先交出一份引用给缓存（ComPtr 拷贝 +1），缓存持有；返回裸指针仅供本帧绘制借用。
  impl_->textLayoutCache.emplace(key, lay);
  return raw;
}

void Renderer::Shutdown() {
  if (impl_) {
    impl_->iconCache.clear();
    impl_->iconBoundsCache.clear();
    impl_->iconFailRetryAt.clear();
    impl_->textLayoutCache.clear();
    impl_->rt.Reset();
    impl_->target.Reset();
    impl_->cachedW = impl_->cachedH = 0;
    impl_->nameFormat.Reset();
    impl_->emptyFormat.Reset();
    impl_->badgeFormat.Reset();
    // B7b-3b/3c：气泡槽位（格式 + 位图 + 目标）一并释放 —— 漏掉它们会在
    //   "设置里切 DPI/重置渲染器"的路径上留下一个指向已销毁工厂的格式对象。
    impl_->bubbleRt.Reset();
    impl_->bubbleTarget.Reset();
    impl_->bubbleFormat.Reset();
    impl_->bubbleW = impl_->bubbleH = 0;
    impl_->bubbleFormatScale = -1;
    impl_->wic.Reset();
    impl_->dwrite.Reset();
    impl_->d2d.Reset();
    delete impl_;
    impl_ = nullptr;
  }
  d2d_ = nullptr;
  dwrite_ = nullptr;
}
}  // namespace mf
