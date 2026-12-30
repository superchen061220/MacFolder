#pragma once
#include "ui/Renderer.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <unordered_map>
#include <vector>
#include <cmath>
#include <algorithm>

namespace mf {
using Microsoft::WRL::ComPtr;
// ---- B7b-3b/3c（2026-10-28）：气泡的**唯一几何口径**（DIP）----
//   量测（MeasureBubble）、出图（RenderBubble）、以及产品侧的落位（BubbleWindow::PlaceFor）
//   都从这里取，别在调用点写死数字 —— 否则"量出来 40px 高、画出来 44px 高"会裁掉描边。
inline constexpr float kBubbleFontDip = 12.0f;    // 字号（与条目名的 11 DIP 刻意不同：气泡要更"短促"）
inline constexpr float kBubbleLineDip = 17.0f;    // 单行行高（1.42×字号，比名称行略松：气泡只有一行）
inline constexpr float kBubblePadXDip = 10.0f;    // 文本左/右内边距
inline constexpr float kBubblePadYDip = 6.0f;     // 文本上/下内边距
inline constexpr float kBubbleRadiusDip = 10.0f;  // 圆角
//   ⚠ 气泡**不是玻璃**（D74 无背板口径不变）：不采样背板、不做透镜/色散。
//     一层高不透明度底 + 1px 描边 —— 它要在**任何**壁纸/窗口上都可读，而玻璃做不到这一点。

struct Renderer::Impl {
  SharedD2DFactory d2d;
  ComPtr<IDWriteFactory> dwrite;
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IDWriteTextFormat> nameFormat;
  ComPtr<IDWriteTextFormat> emptyFormat;
  ComPtr<IDWriteTextFormat> badgeFormat;
  ComPtr<IDWriteTextFormat> labelFormat;   // B4k：收起态标签（块下自定义名）
  std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap>> iconCache;
  // 2026-12-29：图标有效非透明像素归一化包围盒缓存（0..1，供收起态 3×3 视觉归一化）
  std::unordered_map<std::wstring, D2D1_RECT_F> iconBoundsCache;
  // 2026-10-28（P0-2）：图标解码**失败**的负缓存。
  //   为什么必须有：`getIcon` 在条目绘制路径上每帧被调（形变期 + 收起态微预览 + 面板条目），
  //   失败时原先什么也不记 —— 于是一个坏/被占用的 PNG 会变成"每帧重新 WIC 解码 + 每帧一条
  //   Warn 日志"，而 `Log::Write` 每条都 fflush ⇒ 一段动画 300~400 次解码 + 同量级磁盘刷写
  //   （实测单帧 2.0ms → 5ms+，日志几十 MB）。
  //   retryAt：失败后 3s 才允许重试（图标可能正被杀软短暂锁住/刚重新生成）。
  std::unordered_map<std::wstring, uint64_t> iconFailRetryAt;
  int cachedFormatScale = -1;   // 字号随 DPI 变 → 缩放档变化时重建 TextFormat
  // KI-289：图标解码 + 缓存（实现在本文件；RenderPass 的 lambda 与预热路径共用它）
  ComPtr<ID2D1Bitmap> GetIconCached(ID2D1RenderTarget* renderTarget, float scale, const std::wstring& path);

  // ---- B7c 热点①（2026-10-20）：WIC 目标位图 + D2D render target 按**尺寸**复用 ----
  //   原先每帧 `wic->CreateBitmap` + `CreateWicBitmapRenderTarget`（各一次 COM 对象创建）。
  //   尺寸不变时可以整帧复用；尺寸变（动画中逐帧变）时重建。
  //   ⚠ `iconCache` 里的位图由 `rt->CreateBitmapFromWicBitmap` 创建、依附于 rt
  //     ⇒ 重建 rt 时必须整体 clear（否则跨 rt 复用，行为未定义）。
  ComPtr<IWICBitmap> target;
  ComPtr<ID2D1RenderTarget> rt;
  int cachedW = 0;
  int cachedH = 0;

  // ---- B7b-3b/3c（2026-10-28）：气泡专用槽位（**不复用上面那对**）----
  //   为什么必须分开：上面那对按"面板尺寸"复用，气泡尺寸完全不同 ⇒ 共用一个槽位会让
  //   面板的 rt 在"气泡弹出/消失"时各重建一次（一次 ~0.3ms + 位图重分配）。
  //   所以这里独立一对，气泡自身的尺寸也按"尺寸不变即复用"。
  ComPtr<IDWriteTextFormat> bubbleFormat;
  int bubbleFormatScale = -1;
  ComPtr<IWICBitmap> bubbleTarget;
  ComPtr<ID2D1RenderTarget> bubbleRt;
  int bubbleW = 0;
  int bubbleH = 0;

  // ---- B7c 热点②（2026-10-20）：条目名 `IDWriteTextLayout` 复用 ----
  // 为什么可以缓存（实测前提，勿凭猜改）：形变期名称框的**宽高与行距在整段动画里是常量** ——
  //   `nameW = cellW − 8·scale`、`nameLines = NameLineCapacity(...)`、`shrink = avail/need`
  //   全部只依赖 layout/DPI，而**动画期间变的是绘制位置**（`nameBoxAt` 的 x/y 随 mt 插值），
  //   不是文本布局参数。故同一 (文本, 格式, 宽, 高, 行距) 的 layout 每帧都是逐字节等价的对象。
  // 失效条件（缺一个就会画错）：`cachedFormatScale` 变了（字号档变化 ⇒ 上面四个格式被 Reset）
  //   必须整体 clear —— 否则 layout 仍持有**已失效的 TextFormat**，画面会停在旧字号上。
  // 键里带"行距"而不只带宽高：行距由 shrink 派生，shrink 又依赖图标尺寸/DPI。
  struct TextLayoutKey {
    std::wstring text;
    int kind = 0;        // 0 = 条目名（nameFormat）· 1 = 收起态标签（labelFormat）
    int w = 0, h = 0;    // 取整后的像素宽高（布局只认浮点，但同一档内的亚像素差异不影响排版）
    int spacing = 0;     // 行距取整（kNameLineDip * scale * shrink）
    bool operator==(const TextLayoutKey& o) const {
      return kind == o.kind && w == o.w && h == o.h && spacing == o.spacing && text == o.text;
    }
  };
  struct TextLayoutKeyHash {
    size_t operator()(const TextLayoutKey& k) const {
      size_t h = std::hash<std::wstring>()(k.text);
      h = h * 1315423911u + (size_t)k.kind;
      h = h * 1315423911u + (size_t)k.w;
      h = h * 1315423911u + (size_t)k.h;
      h = h * 1315423911u + (size_t)k.spacing;
      return h;
    }
  };
  std::unordered_map<TextLayoutKey, ComPtr<IDWriteTextLayout>, TextLayoutKeyHash> textLayoutCache;

  // ---- 2026-10-22：样板镜面层缓存（Avenra computeSpecular）----
  ComPtr<ID2D1Bitmap> specularBmp;
  int specularW = 0;
  int specularH = 0;
  float specularRadius = 0.0f;
  // 收起态 tile 单独一份（尺寸与面板不同，避免来回切换时反复重建）
  ComPtr<ID2D1Bitmap> specularTileBmp;
  int specularTileW = 0;
  int specularTileH = 0;
  float specularTileRadius = 0.0f;

  // ---- 2026-10-22 iOS 26：整块玻璃贴图缓存 ----
  //   为什么必须缓存：透镜是逐像素的（每像素一次 p-范数 + 3 次双线性采样），
  //   展开动画期间窗口每帧变形 ⇒ 若每帧重算，光玻璃就吃掉整个 16.7ms 预算。
  //   做法：**按终态面板几何**算一张，动画期把它缩放画进当前容器矩形。
  //     玻璃变小 ⇒ 折射带按比例变窄，这在物理上也是对的（小玻璃的边缘透镜本来就浅）。
  //   失效条件（缺一个就会看到旧内容/旧形状）：
  //     · 面板尺寸或圆角变了（布局/DPI 变化）
  //     · 折射强度变了（设置滑块）
  //     · **背板内容变了**（桌面刷新）—— 用稀疏采样戳，不能只看指针：
  //       抓帧缓冲是复用的，指针不变而内容会变。
  ComPtr<ID2D1Bitmap> plateBmp;

  // ---- D72（2026-10-23）：形变期玻璃**重组缓存** ----
  //   实测（MF_TRACE_COMPOSE）：275² 合成 3.65ms/帧，而大窗口末段容器每帧只变 1px ——
  //   逐帧重合成把自走循环工作顶过 8.33ms 合成边界（D54 抖动 50%、间隔锁 16.7ms）。
  //   无背板时允许小范围缩放；有背板时，采样位置、尺寸和背景都要匹配。
  ComPtr<ID2D1Bitmap> morphBmp;
  RECT morphScreen{};
  uint64_t morphSeq = 0;
  uint32_t morphStamp = 0;
  bool morphHalfRes = false;
  int morphW = 0, morphH = 0;
  float morphRadius = -1.0f;
  float morphStrength = -1.0f, morphBlur = -1.0f;
  // D77f（2026-10-27）：opacity / veil **必须进缓存键**，否则滑块改了贴图不重建 ⇒
  //   "接了线但没效果"（上一轮就是这样：三个缓存键都只看 strength/blur/seq）。
  float morphOpacity = -1.0f, morphVeil = -1.0f;
  float morphLightShift = 0.0f;
  int plateW = 0;
  int plateH = 0;
  float plateRadiusPx = 0.0f;
  float plateStrength = -1.0f;
  float plateBlur = -1.0f;      // D67：blur 也进缓存键（否则拖滑块贴图不更新）
  float plateOpacity = -1.0f;   // D77f：同上（不透明度滑块）
  float plateVeil = -1.0f;      // D77f：同上（白纱滑块）
  float plateLightShift = 0.0f; // 2026-12-29：量化后的动态边缘光向偏移（度）
  uint32_t plateStamp = 0;
  uint64_t plateSeq = 0;      // 背板序号（精确失效判据，见 RenderInput::backdropSeq）
  RECT plateScreen{};

  // ---- D66（2026-10-22）：收起块的玻璃贴图（**独立缓存**，不与面板贴图抢槽位）----
  //   为什么要单独一份：收起/展开动画里面板贴图按"面板尺寸"缓存复用（形变期一帧都不能重建），
  //   而收起块是**块尺寸**。共用一个槽位会让两者每次切换都互相作废（一次多 3–5ms）。
  ComPtr<ID2D1Bitmap> plateTileBmp;
  int plateTileW = 0;
  int plateTileH = 0;
  float plateTileRadius = 0.0f;
  float plateTileStrength = -1.0f;
  float plateTileBlur = -1.0f;
  float plateTileOpacity = -1.0f;   // D77f：同面板贴图（否则收起块画不出滑块效果）
  float plateTileVeil = -1.0f;
  uint32_t plateTileStamp = 0;
  uint64_t plateTileSeq = 0;
  RECT plateTileScreen{};

  // ---- 容器绘制审计（供探针判"容器是否单一且连续"，见 Renderer.h 的访问器）----
  //   记录的是**真正画下去的那个圆角矩形**（viewport 坐标 + 半径），不是另算一份 ——
  //   照 KI-102 教训：钩子若读缓存/另算，就会出现"产品坏了而钩子仍报 OK"的假绿。
  int auditDraws = 0;
  // ---- D59：上一次 RenderPass **实际采用**的浮点视口（接线层证据，见 Renderer.h 访问器）----
  //   每帧开头先清空，只有真读到 `in.viewportF` 时才写入 ⇒ "忘接线"会如实表现为"空"。
  FloatRect lastViewportF{};
  // D46：容器几何的**完整读回**（第一次画下的那份；见 Renderer.h 的 MorphContainerAudit）
  bool auditRectValid = false;
  float auditRect[6] = {0, 0, 0, 0, 0, 0};
  // KI-266：本帧画出的"空位"个数（见 emptySlotDrawsForTest 的口径说明）
  int emptySlotDraws = 0;

  // ---- 2026-10-31：本帧第 0 个条目的**图标框 / 名称框**（窗口坐标 px）----
  //   slot 0 = 形变单趟（nameBoxAt/itemBoxAt 那趟）· slot 1 = 静止/常规面板趟。
  //   为什么要记"真正用的矩形"：D48 原来靠"全帧白色像素质心"，玻璃镜面环也是近白像素，
  //   实测同一份几何能读出 2.5px 的假差。几何等式不依赖抗锯齿，也不依赖高光位置。
  struct LastItemBox {
    bool ok = false;
    float ix = 0.0f, iy = 0.0f, isz = 0.0f;    // 图标框（左上 + 边长）
    float nx = 0.0f, ny = 0.0f, nw = 0.0f, nh = 0.0f;   // 名称框（左上 + 宽高）
  };
  LastItemBox lastItem[2];

  // ---- D34 形变尺度审计（见 Renderer.h 的 MorphScaleAudit）----
  bool msValid = false;
  float msFrameScale = 0.0f;
  float msContentScale = 0.0f;
  float msFrameAspect = 0.0f;

  bool EnsureFormat(ComPtr<IDWriteTextFormat>* slot, const wchar_t* family, float sizePx,
                    DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT parAlign) const {
    if (slot->Get()) return true;
    ComPtr<IDWriteTextFormat> f;
    HRESULT hr = dwrite->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                         sizePx, L"zh-CN", f.GetAddressOf());
    if (FAILED(hr)) return false;
    f->SetTextAlignment(align);
    f->SetParagraphAlignment(parAlign);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    *slot = f;
    return true;
  }

  // ---- B7b-3b/3c：气泡文本格式（单行 + 不换行 + 靠左 + 纵向居中）----
  //   为什么不走 EnsureFormat：那个函数固定 WRAP（面板用得多行），而气泡**必须**单行 ——
  //   多行气泡会把名字折成两行、宽度算不准，PlaceFor 的居中也会歪。
  //   为什么按 scale 记 key 而不是复用 `cachedFormatScale`：气泡可能在 Render() 之前就被用到
  //   （启动失败提示），那时 cachedFormatScale 还是 -1，跟着它走会永远重建。
  bool EnsureBubbleFormat(float scale) {
    const int key = (int)std::lround(scale * 100.0f);
    if (bubbleFormat.Get() && bubbleFormatScale == key) return true;
    bubbleFormat.Reset();
    ComPtr<IDWriteTextFormat> f;
    const HRESULT hr = dwrite->CreateTextFormat(
        L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, kBubbleFontDip * scale, L"zh-CN", f.GetAddressOf());
    if (FAILED(hr)) return false;
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    bubbleFormat = f;
    bubbleFormatScale = key;
    // 气泡 layout 也进 textLayoutCache（kind=2）⇒ 格式换了必须同批清掉（同 nameFormat 的理由）。
    textLayoutCache.clear();
    return true;
  }
};

}  // namespace mf
