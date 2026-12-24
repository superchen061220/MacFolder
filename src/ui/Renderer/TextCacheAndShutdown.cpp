#include "ui/Renderer/Impl.h"
#include "common/Log.h"
#include "common/Util.h"

namespace mf {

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
