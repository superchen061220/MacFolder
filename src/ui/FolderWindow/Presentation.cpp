#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include <d3d11.h>
#include "ui/GlassShader.h"
#include "ui/Theme.h"
#include "ui/Material.h"
#include "capture/CaptureService.h"

namespace mf {
using namespace folder_detail;

bool FolderWindow::RenderToSurface(double expandProgress, RenderSurface* surface) {
  if (!surface) return false;
  TakeBackdropIfReady();   // D77b：探针/夹具不发消息，出图前主动取一次结果
  RenderInput in;
  in.layout = layout_;
  in.collapsed = !expanded_;
  in.dpi = dpi_;
  in.items = renderItems_;
  in.pageItemOffset = (size_t)layout_.page * layout_.perPage;
  in.label = label_;             // B4k：收起态标签
  const bool paging = anim_.running() && anim_.kind() == AnimKind::Page;
  const bool resizing = anim_.running() && anim_.kind() == AnimKind::Resize;
  in.expandProgress = (paging || resizing) ? 1.0 : expandProgress;
  if (paging) in.pagePosition = PagePosition(expandProgress);
  if (resizing) {
    in.resizeAnim = true;
    in.resizeProgress = expandProgress;
  }
  // 2026-10-22：直接对齐样板（Avenra 位移 + specular 镜面层 + 样板 CSS 边线/内阴影）。
  in.glassStyle = RenderInput::GlassStyle::Sample;
  // D74：产品不读屏后 GPU 玻璃层没有背板可用；内容层必须自己画玻璃体，
  //   否则 DComp 模式会出现“没有玻璃”的透明空面板。RenderGpuGlassFrame 仍会因
  //   backdropCur_ 为空直接返回，因此不会双重叠玻璃。
  in.noGlassBody = false;
  // iOS 26（2026-10-22）：折射强度交给渲染器 —— 它在出图那一刻才知道这块玻璃的精确几何，
  //   是唯一能按 (尺寸, 圆角, 强度) 缓存透镜贴图的地方。换算点仍是 theme::LookForStrength。
  in.glassStrength = (float)glassStrength_;
  in.backdropBlur = (float)backdropBlur_;   // D67
  in.glassOpacity = (float)glassOpacity_;   // D77c：终于有消费方（CPU 玻璃路径）
  in.veilStrength = (float)veilStrength_;
  in.contentDark = contentDark_;            // B7b-1：主题（浅/深/跟随系统）
  in.shadowMarginPx = ShadowMarginPx();     // B7b-4a：外投影（0 = 关闭，旧契约）
  // B7b-2：悬停/按压（收起态不做条目级反馈 ⇒ 恒 -1）
  in.hoverIndex = expanded_ ? hoverIndex_ : -1;
  in.hoverAlpha = (expanded_ && hoverIndex_ >= 0) ? (microAnimActive_ ? hoverAlpha_ : 1.0f) : 1.0f;
  in.pressIndex = expanded_ ? pressIndex_ : -1;
  in.pressAnimIndex = expanded_ ? pressAnimIndex_ : -1;
  in.pressScale = expanded_ ? pressScale_ : 1.0f;
  in.lightShiftDeg = expanded_ ? lightShiftDeg_ : 0.0f;
  // 2026-10-28（P1-3）：拖入插入位（唯一消费方在 Renderer 的条目循环之后）
  in.dropIndex = expanded_ ? dropIndex_ : -1;
  if (expanded_ && idrag_.active && idrag_.moved && !anim_.running()) {
    const int srcIdx = idrag_.hasItemId ? FindItemId(idrag_.fromItemId) : idrag_.from;
    if (srcIdx >= 0 && (size_t)srcIdx < renderItems_.size()) {
      POINT cc = idrag_.cursorScreen;
      if (hwnd_) ScreenToClient(hwnd_, &cc);
      const int perPage = (int)layout_.perPage;
      const int pageBase = (perPage > 0) ? currentPage_ * perPage : 0;
      const int rel = srcIdx - pageBase;
      in.internalDrag.active = true;
      in.internalDrag.sourceItemIdx = (size_t)srcIdx;
      in.internalDrag.sourceCell = (rel >= 0 && rel < layout_.itemsOnPage) ? rel : -1;
      in.internalDrag.cursorClient = cc;
    }
  }
  in.morphScale = morphScaleForTest_;
  // ⚠ KI-177（D56）：`in.morphSingleContent = morphSingleContentForTest_;` **已删除** ——
  //   两趟复合路径删除后该开关恒为真、不再有任何作用（详见 Renderer.h 的同名说明）。
  //   ⚠ 两处赋值点（RenderToSurface / UpdateLayeredContent）必须同步删，否则探针与产品分叉。
  // ---- B7a-2：背板（展开/动画期；不给就走保底材质）----
  std::shared_ptr<std::vector<uint8_t>> backdropKeep;
  std::shared_ptr<std::vector<uint8_t>> backdropSharpKeep;
  RECT backdropRect{};
  int backdropW = 0, backdropH = 0;
  int backdropSharpW = 0, backdropSharpH = 0;
  uint64_t backdropSeq = 0;
  // KI-230：桌面快照独立于旧抓屏服务。按缓存自身的有效性决定是否采样。
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    backdropKeep = backdropCur_;
    backdropSharpKeep = backdropSharpCur_;
    backdropRect = backdropRect_;
    backdropW = backdropW_;
    backdropH = backdropH_;
    backdropSharpW = backdropSharpW_;
    backdropSharpH = backdropSharpH_;
    backdropSeq = backdropSeq_;
  }
  // iOS 26（2026-10-22）：把序号交给渲染器 —— 玻璃贴图按它精确失效，
  //   否则"背后有窗口在动但没碰到稀疏采样点"时玻璃会停在旧画面（用户感知=不实时）。
  in.backdropSeq = backdropSeq;
  if (backdropKeep && !backdropKeep->empty() && backdropRect.right > backdropRect.left) {
    in.backdrop.bgra = backdropKeep->data();
    // ⚠ 用**缓冲区**尺寸（不是 screenRect 的宽高）：宿主快照降过半分辨率
    //   （A4），两者不再相等；用错会让 stride 偏大一倍 ⇒ 越界读。
    in.backdrop.w = (backdropW > 0) ? backdropW : (backdropRect.right - backdropRect.left);
    in.backdrop.h = (backdropH > 0) ? backdropH : (backdropRect.bottom - backdropRect.top);
    in.backdrop.stride = in.backdrop.w * 4;
    in.backdrop.screenRect = backdropRect;
    if (backdropSharpKeep && !backdropSharpKeep->empty() &&
        backdropSharpW > 0 && backdropSharpH > 0 &&
        backdropSharpKeep->size() >= (size_t)backdropSharpW * (size_t)backdropSharpH * 4) {
      in.backdrop.sharpBgra = backdropSharpKeep->data();
      in.backdrop.sharpW = backdropSharpW;
      in.backdrop.sharpH = backdropSharpH;
      in.backdrop.sharpStride = backdropSharpW * 4;
    }
  }
  // 上面 morphScale 仅供探针出"三模型"对照帧；产品默认 Contain
  // ---- 2026-10-15：与 UpdateLayeredContent **同一条路径** ----
  // 定序截图必须走与产品相同的"窗口生长"逻辑，否则探针出的图是旧行为，
  //   与用户实际看到的不一致 —— 这正是本项目反复出现的"夹具与被测对象分叉"
  //   （KI-088/KI-102 同族）。growAnimForTest_ 让探针在动画器未运行时也能走这条路。
  if (resizing) {
    const RECT canvas = AnimCanvas();
    if (canvas.right > canvas.left && canvas.bottom > canvas.top) {
      in.viewportOverride = InflateByShadow(canvas);
      in.viewportF = AnimatedFloatRect(expandProgress);
    }
  } else if (growAnimForTest_ || (anim_.running() && !paging)) {
    const RECT r = AnimatedWidgetRect(expandProgress);
    if (r.right > r.left && r.bottom > r.top) {
      // B7b-4a：与产品路径同款（含外投影边距；margin=0 时逐值不变）
      in.viewportOverride = InflateByShadow(r);   // 本帧窗口矩形（位图尺寸必须与之一致）
      // ---- D59：内容按**精确小数**几何画（亚像素），窗口仍是整数 ----
      //   两者相差 ≤1px（GrowRect 向外取整）⇒ 多出来的边缘是透明区，不参与合成。
      in.viewportF = AnimatedFloatRect(expandProgress);
      in.morphBlockRect = layout_.collapsedWidgetRect;   // 形变起点（块∪标签）
      // ---- D40 夹具修正（2026-10-16，实测抓出）----
      //   ⚠⚠ 这里**必须**与 UpdateLayeredContent 同款地设置 `morphReversed`，
      //     否则探针出的是"反方向"的画面（内容交接方向与窗口生长方向相反）。
      //   实测证据：漏掉本行时，收起序列的前 34 帧**完全没有名称**、第 34 帧才突然出现，
      //     与代码模型（收起应"名称一开始可见、逐渐淡出"）**正好相反** ——
      //     即"夹具与被测对象分叉"（KI-088/KI-102 同族）的又一次实例。
      //   判据只能取自**与产品同向**的帧，故此处补齐。
      in.morphReversed = (anim_.running() && anim_.kind() == AnimKind::Collapse);
    }
  } else if (ShadowMarginPx() > 0) {
    // ---- B7b-4a（2026-10-28）：**静止态**同样要外扩画布 ----
    //   为什么不能省：`UpdateLayeredWindow` 会**按位图尺寸设置窗口大小** ⇒ 静止帧若仍按
    //   内容尺寸出图，窗口会在每帧静止时被缩回原尺寸（投影被裁掉、且窗口尺寸来回抖）。
    in.viewportOverride = InflateByShadow(layout_.widget);
  }
  return renderer_.Render(in, surface);
}

// ---- G4（2026-10-23）：GPU 玻璃帧（仅 DComp 模式、静止态调用）----
//   v1 = GpuGlass::RenderToCpu（GPU 渲 + 回读 ~2ms，静态帧专用）+ UpdateSubresource 上屏。
//   直渲 DComp tile（RenderToRtv 路线）在本机 d3d11.dll AV（SEH 定位 d3d11+0x151A5A），
//   待归因后再切回零拷贝。背板 = backdropCur_（模糊+未饱和），着色器自己做 saturate。
void FolderWindow::RenderGpuGlassFrame() {
  if (gpuDisabled_ || !comp_ || !comp_->ready() || !hwnd_ || !gpu_.ready()) return;

  // 1. 背板快照（互锁）
  //   ⚠⚠ 2026-11-01 修复（越界读）：`bw/bh` 必须取**缓冲区**像素尺寸，不能取 screenRect 的
  //     宽高 —— 宿主快照降过半分辨率（DesktopBackdrop.cpp 的 Downscale2），两者不相等。
  //     修前用 screenRect 算 stride ⇒ RenderToCpu 按 4 倍宽度逐行读该缓冲（堆越界）。
  //     这正是 FolderWindow.h 里那条"用 screenRect 算 w/stride ⇒ 越界读 ⇒ 启动即 SEGV"
  //     的教训在 GPU 分支被重犯；现在尺寸与缓冲在**同一个锁**里取出，保证同源。
  std::vector<uint8_t> bytes;
  std::vector<uint8_t> sharpBytes;
  RECT bdRect{};
  int bw = 0;
  int bh = 0;
  int sw = 0;
  int sh = 0;
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    if (backdropCur_ && backdropRect_.right > backdropRect_.left) {
      bytes = *backdropCur_;
      bdRect = backdropRect_;
      bw = (backdropW_ > 0) ? backdropW_ : (bdRect.right - bdRect.left);
      bh = (backdropH_ > 0) ? backdropH_ : (bdRect.bottom - bdRect.top);
      if (backdropSharpCur_ && backdropSharpW_ > 0 && backdropSharpH_ > 0 &&
          backdropSharpCur_->size() >= (size_t)backdropSharpW_ * (size_t)backdropSharpH_ * 4) {
        sharpBytes = *backdropSharpCur_;
        sw = backdropSharpW_;
        sh = backdropSharpH_;
      }
    }
  }
  if (bytes.empty() || bw <= 0 || bh <= 0) return;   // 无背板帧：玻璃暂缺（首帧短暂）
  // 自检：缓冲字节数必须够 bw×bh×4。不够就拒画（宁可这一帧玻璃缺席，也不越界读）。
  if (bytes.size() < (size_t)bw * (size_t)bh * 4) {
    Log::Warn(L"G4: 背板尺寸与缓冲不一致（" + std::to_wstring(bw) + L"x" + std::to_wstring(bh) +
              L" 需 " + std::to_wstring((unsigned long long)bw * (size_t)bh * 4) + L"B，实际 " +
              std::to_wstring((unsigned long long)bytes.size()) + L"B），跳过本帧");
    return;
  }

  // 2. 几何（与 CPU 玻璃同源口径）
  RECT glassRect;
  float radiusPx;
  const float scale = (float)dpi_ / 96.0f;
  if (expanded_) {
    glassRect = layout_.panel;
    radiusPx = (float)Renderer::kPanelRadiusDip * scale;
  } else {
    glassRect = layout_.icon;
    radiusPx = (float)(glassRect.right - glassRect.left) / 4.0f;
  }
  const int gw = glassRect.right - glassRect.left;
  const int gh = glassRect.bottom - glassRect.top;
  if (gw <= 8 || gh <= 8) return;

  // ⚠ G4 覆盖守卫：背板矩形盖不住玻璃 ⇒ 着色器采样越界 clamp（玻璃内容错位/拉丝）。
  //   触发 FollowBackdrop 自愈（挪订阅区+帧泵），本帧跳过（玻璃用上一帧，下一帧到位）。
  if (!(glassRect.left >= bdRect.left && glassRect.top >= bdRect.top &&
        glassRect.right <= bdRect.right && glassRect.bottom <= bdRect.bottom)) {
    static bool warned = false;
    if (!warned) {
      warned = true;
      Log::Warn(L"G4: 背板 " + std::to_wstring(bw) + L"x" + std::to_wstring(bh) +
                L" 盖不住玻璃 " + std::to_wstring(gw) + L"x" + std::to_wstring(gh) +
                L"（跳过本帧，已触发重订阅）");
    }
    FollowBackdrop();
    return;
  }

  // 3. 参数 + GPU 渲（回读 CPU）
  PlateSpec spec;
  spec.w = gw;
  spec.h = gh;
  spec.radiusPx = radiusPx;
  spec.scale = scale;
  spec.look = theme::LookForStrengthAndBlur((float)glassStrength_, (float)backdropBlur_);
  spec.lightShiftDeg = expanded_ ? lightShiftDeg_ : 0.0f;
  GpuGlassParams p = ParamsFromLook(spec, glassRect, bdRect);
  // 透明度口径：全部由设置面板滑块驱动（G4；默认 0.68 / 0.5 = 用户迭代出的起点）。
  //   baseAlpha = 玻璃体不透明度（越低越透，rim/bevel 公式下边缘密封消重影）；veil = 白纱权重系数。
  p.baseAlpha = (float)glassOpacity_;
  p.tintTopA *= (float)veilStrength_;
  p.tintBottomA *= (float)veilStrength_;
  if (!sharpBytes.empty() && sw > 0 && sh > 0) {
    p.sharpBackdrop = sharpBytes.data();
    p.sharpW = sw;
    p.sharpH = sh;
    p.sharpStride = sw * 4;
    p.lensSharpMix = 0.86f;
  }
  std::vector<uint8_t> glassBgra;
  std::wstring err;
  if (!gpu_.RenderToCpu(p, bytes.data(), bw, bh, (int)bw * 4, &glassBgra, &err)) {
    Log::Warn(L"G4: GPU 玻璃渲染失败: " + err);
    return;
  }

  // 4. 上屏（内容层同款安全路径）+ 定位
  if (!comp_->PresentGlassFrame(glassBgra.data(), gw, gh)) {
    Log::Warn(L"G4: 玻璃呈现失败: " + comp_->lastError());
    return;
  }
  const RECT win = rect();
  comp_->SetGlassOffset(glassRect.left - win.left, glassRect.top - win.top);
}

DWORD RenderGpuGlassFrameGuard(FolderWindow* self, void** faultAddr) {
  __try {
    self->RenderGpuGlassFrame();
    *faultAddr = nullptr;
    return 0;
  } __except ((*faultAddr = GetExceptionInformation()->ExceptionRecord->ExceptionAddress),
              EXCEPTION_EXECUTE_HANDLER) {
    // 定位所属模块（G4 诊断）：从出错地址反查模块 + 偏移
    HMODULE mod = nullptr;
    char name[MAX_PATH] = {0};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)*faultAddr, &mod) && mod) {
      GetModuleFileNameA(mod, name, MAX_PATH);
      const char* base = strrchr(name, '\\');
      fprintf(stderr, "G4[SEH] module=%s offset=0x%llX\n",
              base ? base + 1 : name,
              (unsigned long long)((uintptr_t)*faultAddr - (uintptr_t)mod));
    }
    return GetExceptionCode();
  }
}

void FolderWindow::UpdateLayeredContent(double progress, const POINT* destination) {
  if (!hwnd_) return;
  TakeBackdropIfReady();   // D77b：结果由工作线程放好，这里搬进背板缓存
  // ---- 渲染（B4 切片 2 的 Renderer：D2D → 预乘 BGRA 缓冲）----
  RenderInput in;
  in.layout = layout_;
  in.collapsed = !expanded_;
  in.dpi = dpi_;
  in.items = renderItems_;
  in.pageItemOffset = (size_t)layout_.page * layout_.perPage;
  in.label = label_;             // B4k：收起态标签
  const bool paging = anim_.running() && anim_.kind() == AnimKind::Page;
  const bool resizing = anim_.running() && anim_.kind() == AnimKind::Resize;
  in.expandProgress = (paging || resizing) ? 1.0 : progress;
  if (paging) in.pagePosition = PagePosition(anim_.progress());
  if (resizing) {
    in.resizeAnim = true;
    in.resizeProgress = progress;
  }
  in.glassStyle = RenderInput::GlassStyle::Sample;
  // ---- G4：DComp 模式内容层不画玻璃体（GPU 玻璃层提供）；morph 期间仍用 CPU 玻璃 ----
  const bool morphingNow = anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse);
  // D74：产品不读屏后 GPU 玻璃层没有背板可用；内容层必须自己画玻璃体，
  //   否则 DComp 模式会出现“没有玻璃”的透明空面板。RenderGpuGlassFrame 仍会因
  //   backdropCur_ 为空直接返回，因此不会双重叠玻璃。
  in.noGlassBody = false;
  // iOS 26（2026-10-22）：折射强度交给渲染器 —— 它在出图那一刻才知道这块玻璃的精确几何，
  //   是唯一能按 (尺寸, 圆角, 强度) 缓存透镜贴图的地方。换算点仍是 theme::LookForStrength。
  in.glassStrength = (float)glassStrength_;
  in.backdropBlur = (float)backdropBlur_;   // D67
  in.glassOpacity = (float)glassOpacity_;   // D77c：终于有消费方（CPU 玻璃路径）
  in.veilStrength = (float)veilStrength_;
  in.contentDark = contentDark_;            // B7b-1：主题（浅/深/跟随系统）
  in.shadowMarginPx = ShadowMarginPx();     // B7b-4a：外投影（0 = 关闭，旧契约）
  // B7b-2：悬停/按压（收起态不做条目级反馈 ⇒ 恒 -1）
  in.hoverIndex = expanded_ ? hoverIndex_ : -1;
  in.hoverAlpha = (expanded_ && hoverIndex_ >= 0) ? (microAnimActive_ ? hoverAlpha_ : 1.0f) : 1.0f;
  in.pressIndex = expanded_ ? pressIndex_ : -1;
  in.pressAnimIndex = expanded_ ? pressAnimIndex_ : -1;
  in.pressScale = expanded_ ? pressScale_ : 1.0f;
  in.lightShiftDeg = expanded_ ? lightShiftDeg_ : 0.0f;
  // 2026-10-28（P1-3）：拖入插入位（唯一消费方在 Renderer 的条目循环之后）
  in.dropIndex = expanded_ ? dropIndex_ : -1;
  if (expanded_ && idrag_.active && idrag_.moved && !anim_.running()) {
    const int srcIdx = idrag_.hasItemId ? FindItemId(idrag_.fromItemId) : idrag_.from;
    if (srcIdx >= 0 && (size_t)srcIdx < renderItems_.size()) {
      POINT cc = idrag_.cursorScreen;
      if (hwnd_) ScreenToClient(hwnd_, &cc);
      const int perPage = (int)layout_.perPage;
      const int pageBase = (perPage > 0) ? currentPage_ * perPage : 0;
      const int rel = srcIdx - pageBase;
      in.internalDrag.active = true;
      in.internalDrag.sourceItemIdx = (size_t)srcIdx;
      in.internalDrag.sourceCell = (rel >= 0 && rel < layout_.itemsOnPage) ? rel : -1;
      in.internalDrag.cursorClient = cc;
    }
  }
  in.morphScale = morphScaleForTest_;
  // ⚠ KI-177（D56）：`in.morphSingleContent = morphSingleContentForTest_;` **已删除** ——
  //   两趟复合路径删除后该开关恒为真、不再有任何作用（详见 Renderer.h 的同名说明）。
  //   ⚠ 两处赋值点（RenderToSurface / UpdateLayeredContent）必须同步删，否则探针与产品分叉。
  // ---- B7a-2：背板（展开/动画期；不给就走保底材质）----
  std::shared_ptr<std::vector<uint8_t>> backdropKeep;
  std::shared_ptr<std::vector<uint8_t>> backdropSharpKeep;
  RECT backdropRect{};
  int backdropW = 0, backdropH = 0;
  int backdropSharpW = 0, backdropSharpH = 0;
  uint64_t backdropSeq = 0;
  // KI-230：桌面快照独立于旧抓屏服务。按缓存自身的有效性决定是否采样。
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    backdropKeep = backdropCur_;
    backdropSharpKeep = backdropSharpCur_;
    backdropRect = backdropRect_;
    backdropW = backdropW_;
    backdropH = backdropH_;
    backdropSharpW = backdropSharpW_;
    backdropSharpH = backdropSharpH_;
    backdropSeq = backdropSeq_;
  }
  // iOS 26（2026-10-22）：把序号交给渲染器 —— 玻璃贴图按它精确失效，
  //   否则"背后有窗口在动但没碰到稀疏采样点"时玻璃会停在旧画面（用户感知=不实时）。
  in.backdropSeq = backdropSeq;
  if (backdropKeep && !backdropKeep->empty() && backdropRect.right > backdropRect.left) {
    in.backdrop.bgra = backdropKeep->data();
    // ⚠ 用**缓冲区**尺寸（不是 screenRect 的宽高）：宿主快照降过半分辨率
    //   （A4），两者不再相等；用错会让 stride 偏大一倍 ⇒ 越界读。
    in.backdrop.w = (backdropW > 0) ? backdropW : (backdropRect.right - backdropRect.left);
    in.backdrop.h = (backdropH > 0) ? backdropH : (backdropRect.bottom - backdropRect.top);
    in.backdrop.stride = in.backdrop.w * 4;
    in.backdrop.screenRect = backdropRect;
    if (backdropSharpKeep && !backdropSharpKeep->empty() &&
        backdropSharpW > 0 && backdropSharpH > 0 &&
        backdropSharpKeep->size() >= (size_t)backdropSharpW * (size_t)backdropSharpH * 4) {
      in.backdrop.sharpBgra = backdropSharpKeep->data();
      in.backdrop.sharpW = backdropSharpW;
      in.backdrop.sharpH = backdropSharpH;
      in.backdrop.sharpStride = backdropSharpW * 4;
    }
  }
  // ---- KI-229：背板"断流"计数（防回归判据，见头文件 backdropMissFrames_）----
  //   "上一帧有背板、这一帧没有" = 用户看到的一次闪动；冷启动一直没有不算。
  {
    const bool has = in.backdrop.valid();
    if (!has && hadBackdropLastFrame_) ++backdropMissFrames_;
    hadBackdropLastFrame_ = has;
  }

  // ---- 2026-10-15：窗口生长 —— 渲染原点 = **当前画布**，并告知形变起点 ----
  // 位图尺寸必须与窗口尺寸一致，否则 ULW 会把它拉伸/裁切（观感是"内容跳变"）。
  // ---- 2026-11-03（KI-290）：画布 = **两端并集**（整段动画不变），内容按 `viewportF` 动 ----
  //   这是本轮"减复杂度"的核心：动画期位图/RT/DIB/ULW 表面尺寸**恒定** ⇒ 不再每帧重建。
  //   内容几何仍逐帧变（`AnimatedFloatRect`），窗口边界对用户不可见（alpha=0 透明区）。
  if (resizing) {
    const RECT canvas = AnimCanvas();
    if (canvas.right > canvas.left && canvas.bottom > canvas.top) {
      in.viewportOverride = InflateByShadow(canvas);
      in.viewportF = AnimatedFloatRect(progress);
    }
  } else if (anim_.running() &&
      (anim_.kind() == AnimKind::Expand || anim_.kind() == AnimKind::Collapse)) {
    const RECT canvas = AnimCanvas();
    if (canvas.right > canvas.left && canvas.bottom > canvas.top) {
      in.viewportOverride = InflateByShadow(canvas);
      in.viewportF = AnimatedFloatRect(progress);
      in.morphBlockRect = layout_.collapsedWidgetRect;
      // 收起时内容交接必须**反向**（见 Renderer::morphReversed 说明）
      in.morphReversed = (anim_.kind() == AnimKind::Collapse);
    }
  } else if (ShadowMarginPx() > 0) {
    // ---- B7b-4a（2026-10-28）：静止帧同样要外扩画布 ----
    //   `UpdateLayeredWindow` 会按位图尺寸设窗口大小 ⇒ 静止帧若按内容尺寸出图，
    //   窗口会在每帧静止时被缩回内容大小（投影被裁、窗口尺寸来回抖）。
    in.viewportOverride = InflateByShadow(layout_.widget);
  }

  RenderSurface s;
  const double tRender0 = anim_.Now();
  if (!renderer_.Render(in, &s)) {
    // 渲染失败**不许**静默返回：保留旧内容 + 明确报错（否则"黑窗"会被当成"本来就这样"）
    Log::Error(L"FolderWindow: Renderer 失败，本次不更新内容");
    return;
  }
  frameTotals_.sumRenderMs += (anim_.Now() - tRender0);   // B7c：渲染段（只读诊断，见头文件说明）
  const double tSubmit0 = anim_.Now();

  const int w = s.w;
  const int h = s.h;
  // ---- 2026-10-31：记下"这一帧**真的上屏了**"的窗口尺寸与面板相对偏移（拖动跳过判据用）----
  //   ⚠ 位置有讲究：必须
  //     ① 在 `UpdateLayeredContent` 里（动画帧只走 TickAnimation，放重排处会让缓存落后）；
  //     ② 在**提交成功之后**（DComp 的 PresentContent / ULW 的 UpdateLayeredWindow 各自成功后）。
  //   曾经写在"渲染成功、提交之前"—— 那样一旦提交失败（DComp 设备丢失 / ULW 拒绝），
  //   缓存会记下一个**从未上屏**的几何，下一帧据此跳过重绘 ⇒ 画面永久停在旧内容。
  auto markDrawn = [&]() {
    const RECT vp = in.viewportOverride;
    const int m = ShadowMarginPx();
    drawnW_ = w;
    drawnH_ = h;
    if (vp.right > vp.left && vp.bottom > vp.top) {
      drawnRelL_ = layout_.panel.left - (vp.left + m);
      drawnRelT_ = layout_.panel.top - (vp.top + m);
    } else {
      drawnRelL_ = layout_.panel.left - layout_.widget.left;
      drawnRelT_ = layout_.panel.top - layout_.widget.top;
    }
    drawnValid_ = true;
  };

  // ---- G2（2026-10-23）：DComp 呈现路径（G1 可见性证明通过，D64 解封）----
  //   渲染器输出已是预乘 BGRA（与 ULW 同一份），直接进 DComp surface。
  //   失败退回下面的 ULW 路径（记日志，不静默 —— "黑窗不许被当成本来就这样"）。
  if (comp_ && comp_->ready() && !s.bgra.empty()) {
      if (!morphingNow) {
      void* fault = nullptr;
      const DWORD code = RenderGpuGlassFrameGuard(this, &fault);
      if (code != 0) {
        Log::Error(L"G4: GPU 玻璃渲染异常 code=" + std::to_wstring((unsigned long)code) +
                   L"（本帧起停用玻璃层，内容层不受影响）");
        gpuDisabled_ = true;   // SEH 捕获后停用玻璃层，避免每帧异常
      }
    }
    if (comp_->PresentContent(s.bgra.data(), w, h)) {
      markDrawn();          // 上屏成功才算"这一帧有效"（见 markDrawn 处注释）
      ++frames_;
      frameTotals_.sumSubmitMs += (anim_.Now() - tSubmit0);
      return;
    }
    Log::Error(std::wstring(L"FolderWindow: DComp 呈现失败，本帧退回 ULW: ") +
               comp_->lastError());
  }

  // ---- B7c 热点③（2026-10-20）：按**尺寸**复用 DC + DIB section ----
  //   原先每帧 GetDC + CreateCompatibleDC + CreateDIBSection + 整幅 memcpy + 三个删除。
  //   实测这段合计只有 **0.33ms**（提交=字段），所以本条的收益上限就是那 0.33ms；
  //   做它是为了让"尺寸不变"的帧（静止重绘、翻页、生长动画里尺寸未变的帧）不再重建 GDI 对象。
  //   ⚠ 尺寸一变就重建（动画期逐帧变 ⇒ 这部分仍每帧重建，如实登记，不宣称收益）。
  //   ⚠ UpdateLayeredWindow 会在**返回前**读走 memDC 的内容，故 DIB 跨帧复用是安全的。
  if (submission_.dibW != w || submission_.dibH != h || !submission_.dibBmp || !submission_.dibDc) {
    if (submission_.dibDc && submission_.dibOld) { SelectObject(submission_.dibDc, submission_.dibOld); submission_.dibOld = nullptr; }
    if (submission_.dibBmp) { DeleteObject(submission_.dibBmp); submission_.dibBmp = nullptr; }
    if (submission_.dibDc) { DeleteDC(submission_.dibDc); submission_.dibDc = nullptr; }
    if (submission_.screenDc) { ReleaseDC(hwnd_, submission_.screenDc); submission_.screenDc = nullptr; }

    submission_.screenDc = GetDC(hwnd_);
    submission_.dibDc = CreateCompatibleDC(submission_.screenDc);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    submission_.dibBmp = CreateDIBSection(submission_.screenDc, &bi, DIB_RGB_COLORS, &submission_.dibBits, nullptr, 0);
    if (!submission_.dibBmp || !submission_.dibDc) {
      Log::Error(L"FolderWindow: CreateDIBSection 失败 err=" + std::to_wstring(GetLastError()));
      if (submission_.dibBmp) { DeleteObject(submission_.dibBmp); submission_.dibBmp = nullptr; }
      if (submission_.dibDc) { DeleteDC(submission_.dibDc); submission_.dibDc = nullptr; }
      if (submission_.screenDc) { ReleaseDC(hwnd_, submission_.screenDc); submission_.screenDc = nullptr; }
      submission_.dibW = submission_.dibH = 0;
      return;
    }
    submission_.dibOld = SelectObject(submission_.dibDc, submission_.dibBmp);
    submission_.dibW = w;
    submission_.dibH = h;
  }
#ifdef MF_WITH_PROBES
  // 在新位图上屏前，旧画面仍应处在原尺寸的窗口内。
  if (drawnValid_ && (drawnW_ != w || drawnH_ != h)) {
    ++surfaceResizeCount_;
    const RECT before = rect();
    if (before.right - before.left != drawnW_ || before.bottom - before.top != drawnH_)
      ++earlyResizeCount_;
  }
#endif
  HDC screen = submission_.screenDc;
  HDC mem = submission_.dibDc;
  void* bits = submission_.dibBits;
  // 渲染器输出的已是 ULW 需要的预乘 alpha —— **整块拷入**（B1 的 GDI 画法不再使用）
  if (!s.bgra.empty() && bits) memcpy(bits, s.bgra.data(), s.bgra.size());

  POINT ptSrc{0, 0};
  SIZE sz{(LONG)w, (LONG)h};
  BLENDFUNCTION bf{};
  bf.BlendOp = AC_SRC_OVER;
  bf.SourceConstantAlpha = 255;
  bf.AlphaFormat = AC_SRC_ALPHA;

  // B1 复检教训（务必保留）：pptDst 必须传 **NULL** —— 非 NULL 时 UpdateLayeredWindow
  //   会连同位置一起设置，每次重绘都把窗口搬回 (0,0)（KI-055）。
  // 一次提交屏幕原点、尺寸和像素，避免旧画面在新原点显示一帧。
  // ULW 也会同步触发 WM_WINDOWPOSCHANGED，不能把画布原点写回用户锚点。
  const bool wasMoving = selfMoving_;
  if (destination) selfMoving_ = true;
  POINT dst = destination ? *destination : POINT{};
  BOOL ok = UpdateLayeredWindow(hwnd_, screen, destination ? &dst : nullptr,
                                &sz, mem, &ptSrc, 0, &bf, ULW_ALPHA);
  selfMoving_ = wasMoving;
  if (!ok) {
    Log::Error(std::wstring(L"FolderWindow: UpdateLayeredWindow 失败 err=") +
               std::to_wstring(GetLastError()));
  } else {
    markDrawn();          // 上屏成功才算"这一帧有效"（同 DComp 分支）
    ++frames_;
  }

  frameTotals_.sumSubmitMs += (anim_.Now() - tSubmit0);   // B7c：提交段（只读诊断）
}

namespace folder_detail {
void SubmitSurface::Release(HWND hwnd) {
  // 顺序不能反：先把旧对象选回 DC，再删位图与 DC（否则位图仍被选中 ⇒ 删除失败/泄漏）。
  if (dibDc && dibOld) { SelectObject(dibDc, dibOld); dibOld = nullptr; }
  if (dibBmp) { DeleteObject(dibBmp); dibBmp = nullptr; }
  if (dibDc) { DeleteDC(dibDc); dibDc = nullptr; }
  if (screenDc && hwnd) { ReleaseDC(hwnd, screenDc); }
  screenDc = nullptr;
  dibBits = nullptr;
  dibW = dibH = 0;
}
}  // namespace folder_detail
}  // namespace mf
