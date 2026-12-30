// MacFolder · ui/Renderer.cpp
// B4 切片 2 实现。材质口径见 Renderer.h 头部（逐条对应 UI-v3 §3.1/§5 的 token）。
//
// 渲染路径（实测决定，勿凭猜改）：
//   `IWICImagingFactory::CreateBitmap(GUID_WICPixelFormat32bppPBGRA)` →
//   `ID2D1Factory::CreateWicBitmapRenderTarget(format=B8G8R8A8_UNORM, alpha=PREMULTIPLIED)`
//   → 画 → `IWICBitmap::Lock` 取回像素。
//   为什么不用 `ID2D1DCRenderTarget` + 自建 DIB：DC 目标对"预乘 alpha"的支持在各版本上行为不一，
//   而 B1 已经踩过"GDI 不写 alpha"（KI-056）。WIC 位图目标明确支持 PREMULTIPLIED，且与随后的
//   PNG 编码共用同一个 WIC 工厂。**渲染目标 DPI 固定 96**：本渲染器一切坐标都用**物理像素**
//   （LayoutResult 也是物理像素），DIP 常量在这里按 dpi/96 手工换算，保证只有一套坐标系。

#include "ui/Renderer.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace mf {
double animNowMsForTest() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace mf

// D70（2026-10-23）：玻璃体不透明度（三处合成点共用：面板贴图 / 形变期逐帧玻璃 / 收起块贴图）。
//   有背板时 ComposeGlass 的 alpha = 此值（0.85 = 85% 模糊背景 + 15% 真透，用户裁定"背景不透明"打回）。
static constexpr float kGlassBodyOpacity = 0.85f;   // 默认档（RenderInput::glassOpacity 的默认值）
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "ui/GlassShader.h"
#include "ui/Material.h"
#include "ui/Theme.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")

#include "ui/Renderer/Impl.h"
#include "ui/Renderer/Geometry.h"
#include "ui/Renderer/PaintPass.h"

namespace mf {
using namespace drawing;

namespace {
// 只保存普通指针和计数，线程退出时不再执行 COM 操作。
thread_local ID2D1Factory1* sharedFactory = nullptr;
thread_local unsigned factoryUsers = 0;
}

HRESULT SharedD2DFactory::Acquire() {
  if (ptr_) return S_OK;
  if (!sharedFactory) {
    const HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &sharedFactory);
    if (FAILED(hr)) return hr;
  }
  ptr_ = sharedFactory;
  ++factoryUsers;
  return S_OK;
}

void SharedD2DFactory::Reset() {
  if (!ptr_) return;
  auto* factory = ptr_;
  ptr_ = nullptr;
  if (--factoryUsers == 0) {
    sharedFactory = nullptr;
    factory->Release();
  }
}

Renderer::~Renderer() { Shutdown(); }

bool Renderer::Init() {
  if (ready()) return true;
  if (!impl_) impl_ = new Impl();

  HRESULT hr = impl_->d2d.Acquire();
  if (FAILED(hr)) {
    Log::Error(L"Renderer: D2D1CreateFactory 失败 " + HrText(hr));
    return false;
  }
  hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                           reinterpret_cast<IUnknown**>(impl_->dwrite.GetAddressOf()));
  if (FAILED(hr)) {
    Log::Error(L"Renderer: DWriteCreateFactory 失败 " + HrText(hr));
    return false;
  }
  hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(impl_->wic.GetAddressOf()));
  if (FAILED(hr)) {
    Log::Error(L"Renderer: WIC 工厂创建失败 " + HrText(hr));
    return false;
  }
  d2d_ = impl_->d2d.Get();
  dwrite_ = impl_->dwrite.Get();
  Log::Info(L"Renderer: D2D/DWrite/WIC 就绪");
  return true;
}

bool Renderer::RenderPass(const RenderInput& in, RenderSurface* surface) {
  if (!surface) return false;
  surface->bgra.clear();
  surface->w = surface->h = 0;
  if (!in.layout.ok) {
    Log::Error(L"Renderer: layout 无效（ok=false），拒绝渲染");
    return false;
  }
  if (!Init()) return false;

  // ---- 2026-10-15：渲染原点 = 当前**窗口**矩形（窗口生长）----
  // viewportOverride 有效时用它；否则维持旧行为（origin = layout.widget 终态包围盒）。
  // 为什么必须支持覆写：窗口生长期间窗口矩形每帧在变，若仍按终态尺寸作图，
  //   位图与窗口尺寸不匹配 —— ULW 会拉伸/裁切，观感是"内容跳变"。
  RECT origin = in.layout.widget;
  const bool hasViewport = (in.viewportOverride.right > in.viewportOverride.left &&
                            in.viewportOverride.bottom > in.viewportOverride.top);
  if (hasViewport) origin = in.viewportOverride;
  const int w = origin.right - origin.left;
  const int h = origin.bottom - origin.top;
  if (w <= 0 || h <= 0) {
    Log::Error(L"Renderer: 包围盒非正 " + std::to_wstring(w) + L"x" + std::to_wstring(h));
    return false;
  }
  const float scale = (float)in.dpi / 96.0f;

  // ---- D59（2026-10-21）：**亚像素视口** —— 把"位图尺寸"与"内容几何"解耦 ----
  //   背景（known-issues §57.3）：窗口矩形只能是整数，动画后段每帧尺寸变化 <1px
  //   ⇒ `lround` 之后屏幕上是"隔 1~3 帧跳 1px"，用户描述为"末段发涩"。
  //   ⇒ 位图仍是整数窗口尺寸（ULW 的硬要求），但**内容/容器**按 `viewportF` 的精确小数
  //     缩放与平移画进去；D2D 的抗锯齿会把 0.3px 的位移如实表达成边缘 alpha 的变化。
  //   ⚠ `vl/vt` 是"视口相对位图原点"的偏移（通常 |·| ≤ 1px，可为负：取整向外时窗口略大）。
  //     整幅透明区不参与合成，故窗口比内容大一点在观感上无代价。
  float vl = 0.0f, vt = 0.0f, vw = (float)w, vh = (float)h;
  const bool hasVpF = hasViewport && in.viewportF.valid();
  impl_->lastViewportF = FloatRect{};   // 每帧先清（接线层证据：没赋值就必须表现为"空"）
  if (hasVpF) impl_->lastViewportF = in.viewportF;
  if (hasVpF) {
    vl = in.viewportF.left - (float)origin.left;
    vt = in.viewportF.top - (float)origin.top;
    vw = in.viewportF.right - in.viewportF.left;
    vh = in.viewportF.bottom - in.viewportF.top;
    if (vw <= 0.0f || vh <= 0.0f) {   // 异常兜底：退回整数视口（不猜）
      vl = vt = 0.0f;
      vw = (float)w;
      vh = (float)h;
    }
  }

  const int scaleKey = (int)std::lround(scale * 100.0f);
  if (impl_->cachedFormatScale != scaleKey) {
    impl_->nameFormat.Reset();
    impl_->emptyFormat.Reset();
    impl_->badgeFormat.Reset();
    impl_->labelFormat.Reset();
    impl_->cachedFormatScale = scaleKey;
    // ⚠ B7c 热点②：缓存的 layout **持有 TextFormat**（SetTrimming 还额外持有 trimming sign），
    //   格式被 Reset 后旧 layout 仍指向旧字号对象 ⇒ 必须同批清掉，否则 DPI 切换后字号停在旧档。
    //   把它们绑在同一处失效，是"单一失效点"原则：只允许这里 clear。
    impl_->textLayoutCache.clear();
    // A4（KI-198）：图标位图**按绘制尺寸（48 DIP × scale）解码** ⇒ DPI 换档后旧位图会被
    //   放大（糊）。只在**字号档变化**时清（DPI 变才发生），不要改到"尺寸变化"处 ——
    //   那会每帧重解码 9 张 PNG（2026-10-20 实测：单帧 1.9ms→3.5ms、抖动门禁当场报红）。
    impl_->iconCache.clear();
    impl_->iconBoundsCache.clear();
    impl_->iconFailRetryAt.clear();
  }
  if (!impl_->EnsureFormat(&impl_->nameFormat, L"Segoe UI Variable Text", kNameFontDip * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR) ||
      !impl_->EnsureFormat(&impl_->emptyFormat, L"Segoe UI Variable Text", kEmptyFontDip * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER) ||
      !impl_->EnsureFormat(&impl_->badgeFormat, L"Segoe UI Variable Text", 10.0f * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER) ||
      !impl_->EnsureFormat(&impl_->labelFormat, L"Segoe UI Variable Text", kLabelFontDip * scale,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER)) {
    Log::Error(L"Renderer: CreateTextFormat 失败");
    return false;
  }

  // ---- 渲染目标：WIC 位图（预乘 alpha）----
  // ---- B7c 热点①（2026-10-20）：按**尺寸**复用 bitmap + render target ----
  //   为什么可以复用（实测前提）：同一个 `IWICBitmap` 上的 `CreateWicBitmapRenderTarget` 每帧
  //   都能 `BeginDraw/Clear/EndDraw` 重画，像素会如实反映本帧；而动画期窗口尺寸逐帧在变。
  //   ⇒ 尺寸不变时复用、尺寸变了重建。展开/收起会让尺寸连续变化，所以本条主要收益在
  //     **静止态重绘、翻页、以及尺寸停留的帧**；对"逐帧变大小"的生长阶段收益有限（如实登记）。
  //   ⚠ 失效联动（实测教训，2026-10-20 本轮踩过，别再加回来）：
  //     最初这里写了 `impl_->iconCache.clear()`（理由是"图标位图由旧 rt 创建"）。
  //     **实测是灾难性的**：动画期窗口尺寸逐帧在变 ⇒ 每帧都走本分支 ⇒ 每帧重解码 9 张 PNG
  //     ⇒ 渲染 1.9ms → **3.5ms**、最大帧耗时 10ms → 17ms ⇒ D54 抖动率门禁**当场报红**
  //     （展开 5.8% / 收起 3.2%，上界 3%）。单变量对照（stash 掉本改动）证实根因就是它。
  //     **结论：不要清。** 原实现本来就每帧新建 rt 却让 iconCache 跨 rt 存活，
  //     90 条渲染像素断言长期全绿 —— 说明 `CreateBitmapFromWicBitmap` 的产物在实际使用中
  //     不依赖创建它的 rt 存活。保持既有行为，不引入"看似正确"的连锁失效。
  if (impl_->cachedW != w || impl_->cachedH != h || !impl_->target || !impl_->rt) {
    impl_->target.Reset();
    impl_->rt.Reset();
    // ---- 2026-11-30（P3-D）：D72 重组缓存的位图**必须**随 RT 一起作废 ----
    //   `morphBmp` 由 `rt->CreateBitmap` 创建（见下方形变玻璃合成），资源域绑定**旧 rt**；
    //   RT 在这里重建后继续拿它 `DrawBitmap` 会返回 D2DERR_WRONG_RESOURCE_DOMAIN，
    //   而命中判据只看 morphW/H/radius/strength/... ⇒ `cacheHit` 持续为真、`morphGlassDrawn`
    //   也被置真 ⇒ **整段动画一路画不出玻璃**（表现：尺寸/DPI 变化后展开，玻璃是空的）。
    //   静止态零成本（这里本来就在重建路径上）。
    impl_->morphBmp.Reset();
    impl_->morphW = impl_->morphH = 0;
    HRESULT hrT = impl_->wic->CreateBitmap((UINT)w, (UINT)h, GUID_WICPixelFormat32bppPBGRA,
                                           WICBitmapCacheOnLoad, impl_->target.GetAddressOf());
    if (FAILED(hrT)) {
      Log::Error(L"Renderer: WIC CreateBitmap 失败 " + HrText(hrT));
      impl_->cachedW = impl_->cachedH = 0;
      return false;
    }
    const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    hrT = impl_->d2d->CreateWicBitmapRenderTarget(impl_->target.Get(), rtProps,
                                                  impl_->rt.GetAddressOf());
    if (FAILED(hrT)) {
      Log::Error(L"Renderer: CreateWicBitmapRenderTarget 失败 " + HrText(hrT));
      impl_->target.Reset();
      impl_->cachedW = impl_->cachedH = 0;
      return false;
    }
    impl_->cachedW = w;
    impl_->cachedH = h;
  }
  IWICBitmap* target = impl_->target.Get();
  ID2D1RenderTarget* rt = impl_->rt.Get();

  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(Rgba(255, 255, 255, 1.0f), brush.GetAddressOf()))) {
    Log::Error(L"Renderer: CreateSolidColorBrush 失败");
    return false;
  }
  // ---- B7b-1（2026-10-24）：本帧的内容调色板（浅/深主题）----
  //   取一次、全程复用：`ContentFor` 是唯一换算点，调用点只负责乘 alpha 梯度。
  //   放在这里（而不是每个分支里各取一次）是为了保证"同一帧内所有内容色同档"。
  const theme::Content pale = theme::ContentFor(in.contentDark);
  rt->BeginDraw();
  rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  rt->Clear(RgbaF(0, 0, 0, 0));

  // ---- B4 切片 4：动画（设计-v4 §4：透明度 0→1、缩放 0.92→1）----
  // ⚠ 实现方式刻意**不用 ID2D1Layer**：KI-075 实测 PushLayer(geometricMask) 会把位图整块裁掉。
  //   这里只用两个稳的手段：`SetTransform`（缩放）+ 取回像素后按进度缩放 alpha（透明度）。
  const float prog = (float)((in.expandProgress <= 0) ? 0 : (in.expandProgress >= 1 ? 1 : in.expandProgress));
  const bool animating = prog < 0.999f;

  // ---- 2026-10-15：形变期的几何（用户口径「以原窗口为基础放大缩小」）----
  // morphFillFrom 有效 ⇒ 把该矩形**映射到整个 viewport** ⇒ 内容随窗口一起缩放。
  //   为什么这才是用户要的：曾试过"窗口作取景框、内容按真实位置绘制"（揭示模型），
  //   观感是"帘子拉开、面板本来就在那儿"，用户否决 —— 要的是**整体放大**。
  //   实测依据（mock-scaled-panel.py）：把面板缩到起点的 120×85，**看上去就是一个迷你文件夹**
  //   （小圆角方 + 3×3 小图标）⇒ 单层缩放即可自然地从"原窗口"长成面板，无需交叉淡变、无重影。
  const bool hasFill = (in.morphFillFrom.right > in.morphFillFrom.left &&
                        in.morphFillFrom.bottom > in.morphFillFrom.top);
  // ---- D43：容器几何按形变进度 t 从"面板"收敛到"收起态的块" ----
  //   （实现在下方 `containerRect` 处；这里只说明**为什么不能改 fillSrc**）
  //   ⚠⚠ 我第一版把收敛写进 `fillSrc`，结果容器仍被 fillXf **拉伸铺满**整个窗口
  //     （视觉是一团圆糊满，实测 edgeMin=0、不透明 7327 vs 目标 3969）—— 因为
  //     `fillXf` 的语义就是"把 fillSrc 逐轴铺满窗口"，改小源矩形只会被重新拉满。
  //   ⇒ `fillSrc` 保持 `in.morphFillFrom` 不变；收敛只作用于**画下去的矩形**
  //     （`containerRect`，窗口坐标）+ 该帧改用 Identity 变换画容器。
  RECT fillSrc = in.morphFillFrom;
  // ⚠ fill 参数提到**函数作用域**（原来 scoped 在 if 里）：形变期"收起趟"要复用
  //   **面板的变换**去画同一个容器，并在画完后把本趟自己的变换恢复回来（KI-124）。
  D2D1::Matrix3x2F fillXf = D2D1::Matrix3x2F::Identity();
  D2D1::Matrix3x2F contentXf = D2D1::Matrix3x2F::Identity();   // 内容用（可能与 fill 不同，见下）
  if (hasFill) {
    // D43：用**收敛后**的矩形算变换（与 drawPanelContainer 同一个源，避免分叉）
    const D2D1_RECT_F f = ToLocal(fillSrc, origin);
    const float fw = f.right - f.left;
    const float fh = f.bottom - f.top;
    // ---- D59：映射目标是 `vw×vh` 的**浮点**视口（左上角在 `vl,vt`），不再是整数位图 ----
    //   `((p − f) · s) + (vl, vt)`：D2D 行向量约定 ⇒ Translation × Scale × Translation。
    const float fx = (fw > 0.0f) ? (vw / fw) : 1.0f;
    const float fy = (fh > 0.0f) ? (vh / fh) : 1.0f;
    fillXf = D2D1::Matrix3x2F::Translation(-f.left, -f.top) * D2D1::Matrix3x2F::Scale(fx, fy) *
             D2D1::Matrix3x2F::Translation(vl, vt);
    rt->SetTransform(fillXf);
    // ---- 内容缩放模型（KI-128）----
    //   容器**永远**用 fillXf（逐轴铺满窗口 —— 这是 KI-124 的硬要求），
    //   只有**内容**可以改成等比：取小（contain，内缩）或取大（cover，裁切），并**居中**。
    //   为什么这样就顺：两趟改用同一个"取小/取大"策略后，内容在屏上的尺度会自动对齐
    //   （实测 p=25%：块趟 15px×1.59=23.9px、面板趟 60px×0.40=24.1px ⇒ 比 0.99），
    //   而现状是各按自己的源矩形逐轴放大 ⇒ 两趟既不同尺寸、又各自被拉伸（+27% vs −15%）。
    contentXf = fillXf;
    if (in.morphScale != RenderInput::MorphScale::Fill && fw > 0.0f && fh > 0.0f) {
      const float s = (in.morphScale == RenderInput::MorphScale::Contain)
                          ? (fx < fy ? fx : fy)      // contain：装得下
                          : (fx > fy ? fx : fy);     // cover  ：铺满（超出被裁）
      const float sw = fw * s, sh = fh * s;
      const float ox = (vw - sw) * 0.5f + vl - f.left * s;
      const float oy = (vh - sh) * 0.5f + vt - f.top * s;
      contentXf = D2D1::Matrix3x2F::Translation(ox, oy) * D2D1::Matrix3x2F::Scale(s, s);
    }
    // ---- D34：把**本帧真正用的两个尺度**记下来（供探针判"内外是否同步"）----
    //   frameScale   = 窗口边长 / 终态面板边长（外框相对终态的尺度）
    //   contentScale = 上面算出的等比因子（内容相对终态的尺度）
    //   "同步"的定义就是这两个数相等。记在**真正算变换的地方**、不另算一份 —— 照 KI-102 教训。
    {
      const D2D1_RECT_F pf = ToLocal(in.layout.panel, origin);
      const float pw = pf.right - pf.left;
      const float frameScale = (pw > 0.0f) ? (vw / pw) : 0.0f;
      const float frameAspect = (vh > 0.0f) ? (vw / vh) : 0.0f;
      AuditMorphScale(frameScale, contentXf._11, frameAspect);
    }
  } else if (animating && !in.collapsed && !hasViewport) {
    // 旧路径（无窗口生长时的"内容缩放"）：保留向后兼容，探针 --test-expand 仍走它。
    const D2D1_RECT_F p = ToLocal(in.layout.panel, origin);
    const float cx = (p.left + p.right) / 2.0f;
    const float cy = (p.top + p.bottom) / 2.0f;
    const float s = 0.92f + 0.08f * prog;
    D2D1::Matrix3x2F m = D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cx, cy));
    rt->SetTransform(m);
  } else {
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
  }

  PaintPass pass{.owner = *this, .in = in, .rt = rt, .brush = brush, .origin = origin,
                 .scale = scale, .vl = vl, .vt = vt, .vw = vw, .vh = vh,
                 .hasFill = hasFill, .fillXf = fillXf, .contentXf = contentXf, .pale = pale};
  if (in.collapsed) {
    pass.DrawCollapsed();
  } else {
    pass.DrawExpanded();
  }

  // ---- B7b-4a：展开态的外投影（收起态已在标签之前画过，这里跳过）----
  //   位置在内容之后、EndDraw 之前：容器已画完 ⇒ 审计几何一定是本帧真正那一份；
  //   而投影整条落在容器外 ⇒ 不会盖住任何内容。
  if (in.shadowMarginPx > 0 && impl_->auditRectValid && !pass.shadowDrawn) {
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    DrawOuterShadow(rt, brush.Get(),
                    RectF(impl_->auditRect[0], impl_->auditRect[1], impl_->auditRect[2],
                          impl_->auditRect[3]),
                    impl_->auditRect[4], impl_->auditRect[5], (float)in.shadowMarginPx);
    pass.shadowDrawn = true;
  }

  const HRESULT end = rt->EndDraw();
  if (FAILED(end)) {
    // 2026-11-01 修复：D2D 的契约是"EndDraw 失败后 render target 处于未定义状态，必须重建"。
    //   修前只 log + return false，`impl_->rt` 原样保留 ⇒ 后续每帧 BeginDraw/EndDraw 继续失败，
    //   画面永久空白/全黑，而日志只有第一条 —— 现场看起来就是"突然不画了"。
    //   清掉 cachedW/H 让下一帧走 1180 行的重建分支（尺寸不变也会重建）。
    Log::Error(L"Renderer: EndDraw 失败 " + HrText(end) + L" —— 已置空 render target，下一帧重建");
    impl_->rt.Reset();
    impl_->target.Reset();
    impl_->cachedW = 0;
    impl_->cachedH = 0;
    return false;
  }

  // ---- 取回像素 ----
  WICRect lockRect{0, 0, w, h};
  ComPtr<IWICBitmapLock> lock;
  HRESULT hr = target->Lock(&lockRect, WICBitmapLockRead, lock.GetAddressOf());
  if (FAILED(hr)) {
    Log::Error(L"Renderer: WIC Lock 失败 " + HrText(hr));
    return false;
  }
  UINT cb = 0;
  BYTE* data = nullptr;
  hr = lock->GetDataPointer(&cb, &data);
  if (FAILED(hr) || !data) {
    Log::Error(L"Renderer: WIC GetDataPointer 失败 " + HrText(hr));
    return false;
  }
  UINT stride = 0;
  lock->GetStride(&stride);
  // 2026-10-25（P3/MSVC C6385）：按 w*4 逐行拷贝前先确认行距与缓冲足够；
  //   合法 WIC 位图通常 stride==w*4，但这条守卫把“读越界”变成可控失败。
  if (stride < (UINT)w * 4u || (size_t)cb < (size_t)stride * (size_t)h) {
    Log::Error(L"Renderer: WIC 回读缓冲不足（cb=" + std::to_wstring(cb) + L" stride=" +
               std::to_wstring(stride) + L" " + std::to_wstring(w) + L"x" + std::to_wstring(h) + L"）");
    return false;
  }
  surface->w = w;
  surface->h = h;
  surface->bgra.resize((size_t)w * (size_t)h * 4);
  for (int y = 0; y < h; ++y) {
    memcpy(surface->bgra.data() + (size_t)y * (size_t)w * 4, data + (size_t)y * stride,
           (size_t)w * 4);
  }
  // 动画的"透明度 0→1"：整幅 alpha 乘进度（预乘缓冲里 alpha 与 RGB 同乘，保持预乘关系）
  //   放在这里而不是用 D2D 层的理由同 SetTransform：**不用 layer**（KI-075）。
  if (animating && !in.collapsed) {
    const int a = (int)std::lround(prog * 255.0f);
    if (a < 255) {
      // 只缩放 alpha：预乘缓冲里 RGB 已按该 alpha 预乘过，故只需同步缩小 alpha，
      //   视觉上等价于"整幅变淡"，且保持预乘关系（ULW 才能正确合成）
      for (size_t i = 3; i < surface->bgra.size(); i += 4) {
        surface->bgra[i] = (uint8_t)((surface->bgra[i] * a) / 255);
      }
    }
  }
  return true;
}

bool Renderer::SavePng(const std::wstring& path, const RenderSurface& s) {
  if (s.w <= 0 || s.h <= 0 || s.bgra.size() < (size_t)s.w * s.h * 4) return false;
  ComPtr<IWICImagingFactory> wic;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(wic.GetAddressOf())))) {
    return false;
  }
  // 预乘 → 直通：PNG 里存的是**非预乘** BGRA；不换算则半透明处偏暗、看图工具显示错误。
  std::vector<uint8_t> straight((size_t)s.w * s.h * 4);
  for (size_t i = 0; i < (size_t)s.w * s.h; ++i) {
    const uint8_t a = s.bgra[i * 4 + 3];
    for (int c = 0; c < 3; ++c) {
      const uint8_t v = s.bgra[i * 4 + c];
      straight[i * 4 + c] =
          (a == 0) ? 0 : (uint8_t)std::min(255, (int)std::lround(v * 255.0 / a));
    }
    straight[i * 4 + 3] = a;
  }

  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> enc;
  ComPtr<IWICBitmapFrameEncode> frame;
  bool ok = false;
  do {
    if (FAILED(wic->CreateStream(stream.GetAddressOf()))) break;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) break;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.GetAddressOf()))) break;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) break;
    if (FAILED(enc->CreateNewFrame(frame.GetAddressOf(), nullptr))) break;
    if (FAILED(frame->Initialize(nullptr))) break;
    if (FAILED(frame->SetSize((UINT)s.w, (UINT)s.h))) break;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) break;
    if (FAILED(frame->WritePixels((UINT)s.h, (UINT)s.w * 4, (UINT)straight.size(),
                                  straight.data())))
      break;
    if (FAILED(frame->Commit())) break;
    if (FAILED(enc->Commit())) break;
    ok = true;
  } while (false);
  return ok;
}

}  // namespace mf
