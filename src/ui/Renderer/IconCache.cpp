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
//   `rt` 只为 `CreateBitmapFromWicBitmap` 服务（位图不依赖它存活，见 cachedW 处的实测结论）。
ComPtr<ID2D1Bitmap> Renderer::Impl::GetIconCached(ID2D1RenderTarget* rt, float scale,
                                                   const std::wstring& path) {
  if (!rt || path.empty()) return nullptr;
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
                         ? rt->CreateBitmapFromWicBitmap(src.Get(), nullptr, b.GetAddressOf())
                         : h4;
  if (FAILED(h5) || !b) {
    Log::Warn(L"Renderer: 图标解码失败(frame/convert/d2dbmp) GetFrame=" + HrText(h2) +
              L" conv=" + HrText(h3) + L" init=" + HrText(h4) + L" d2dbmp=" + HrText(h5) +
              L" — " + path + L"（3s 内不再重试）");
    if (iconFailRetryAt.size() >= kMaxIconFailEntries) iconFailRetryAt.clear();
    iconFailRetryAt[path] = nowTick + 3000;
    return nullptr;
  }
  // 2026-11-01（KI-282）：上限守卫（理由见 kMaxIconCacheEntries 的注释）
  if (iconCache.size() >= kMaxIconCacheEntries) iconCache.clear();
  iconCache.emplace(path, b);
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

}  // namespace mf
