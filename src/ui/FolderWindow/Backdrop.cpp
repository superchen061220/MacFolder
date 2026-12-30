#include "ui/FolderWindow.h"
#include "ui/FolderWindow/Internal.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include "common/Log.h"
#include <algorithm>
#include <cmath>
#include "capture/CaptureService.h"
#include "ui/DesktopBackdrop.h"
#include "ui/Material.h"
#include "ui/Theme.h"

namespace mf {
using namespace folder_detail;

void FolderWindow::RestartBackdropForGlass() {
  // ⚠ 不再要求 `capture_`（DDA）：D77 之后背板来自宿主快照，DDA 服务只是个空壳。
  //   原来这里因 `!capture_` 直接 return ⇒ 无 DDA 时**模糊/强度滑块整体失效**。
  if (!expanded_ || !hwnd_) return;
  RECT travel = rect();
  travel.left = std::min({travel.left, layout_.widget.left, layout_.panel.left});
  travel.top = std::min({travel.top, layout_.widget.top, layout_.panel.top});
  travel.right = std::max({travel.right, layout_.widget.right, layout_.panel.right});
  travel.bottom = std::max({travel.bottom, layout_.widget.bottom, layout_.panel.bottom});
  StopBackdropCapture();
  // force=true：σ 变了，旧背板是按旧半径烘焙的，必须重裁（走全屏原图缓存，约 2ms）
  StartBackdropCapture(travel, false, true);
  Log::Info(L"B7a-2: 折射强度 → " + std::to_wstring(glassStrength_) + L" / 背景模糊 → " +
            std::to_wstring(backdropBlur_) + L"（已重订阅背板）");
}

void FolderWindow::MaybePrewarmBackdrop(bool openingSoon) {
  // 首次展开"先灰后跳"的根因：抓帧首帧要等帧泵 + 材质（实测 ~120ms），而展开动画立刻开始。
  //   收起态先预热一次（订阅 → 首帧 → 立即退订），展开时直接复用；不常驻抓帧。
  // ⚠ 不要求 `capture_`：D77 之后背板来自宿主快照，没有 DDA 服务也要能预热。
  if (!hwnd_ || expanded_ || anim_.running()) return;
  // ---- KI-229（2026-10-27，用户上报「拖动小窗时玻璃背景闪动」）：拖动中**不碰背板** ----
  //   本函数只该回答一件事：「收起态静止时，要不要提前备一张 321×321 的底图」。
  //   但它挂在 `RelayoutAndRedraw()` 末尾（每次重排都调），而拖动时面板几何**每帧都在变**
  //   ⇒ 下面的 `geomChanged` 恒真 ⇒ 旧版每帧 `backdropCur_.reset()`；
  //   而 `StartBackdropCapture` 有 120ms 节流（见该函数 `lastShotRequestMs_` 注释），
  //   绝大多数帧的补抓请求被吞掉 ⇒ 一个 120ms 窗口里「~14 帧没有背板 + 1 帧有」。
  //   `GlassShader` 的 alpha 又按 `hasBg` 二选一（glassOpacity ↔ tint.baseAlpha），
  //   于是上屏变成 ~8Hz 的整块明暗/内容跳变 —— 这就是用户看到的"闪动"。
  //   ⇒ 拖动期间的背板跟随**只由 FollowBackdrop() 负责**（它有 56 DIP 提前量 + 覆盖判定，
  //     且"到达即替换"、从不把手里那张清空）。这里直接退出，一不做作废、二不发请求。
  if (drag_.active) return;
  // D77e：窗口刚建好就预热 ⇒ 冷抓帧会与"立刻点开"的动画撞车（实测掉 5–7 帧）。
  //   按下图标时利用松手前的时间异步预热，不阻塞展开。
  if (!openingSoon && createMs_ > 0.0 && anim_.Now() - createMs_ < (double)kPrewarmDelayMs) {
    SetTimer(hwnd_, kPrewarmTimerId, kPrewarmDelayMs, nullptr);
    return;
  }
  const RECT& pn = layout_.panel;
  if (pn.right <= pn.left || pn.bottom <= pn.top) return;
  // 面板几何变了（尺寸/位置/DPI）⇒ 允许再预热一次
  bool geomChanged = false;
  if (prewarmPanelRect_.right > prewarmPanelRect_.left &&
      (prewarmPanelRect_.left != pn.left || prewarmPanelRect_.top != pn.top ||
       prewarmPanelRect_.right != pn.right || prewarmPanelRect_.bottom != pn.bottom)) {
    geomChanged = true;
  }
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    if (backdropCur_ && backdropRect_.right > backdropRect_.left) {
      // ---- KI-229（2026-10-27）：作废判据从「几何变了/中心距 > 40px」改成「完全画不到」----
      //   ⚠ 旧写法：
      //       if (geomChanged || dx*dx + dy*dy > 40*40) backdropCur_.reset();
      //     它的收益只有一个：面板挪远了以后不再拿旧图采样（避免边缘越界 clamp 拉丝）。
      //     代价却是**接下来若干帧一张背板都没有**（补抓还有 120ms 节流），
      //     而玻璃的 alpha/色源完全由「有没有背板」决定 ⇒ 整块跳变 = 闪动。
      //   ⇒ 正确的取舍是「宁可边缘拉丝一帧，也不要整块消失」：
      //     · 背板是**屏幕坐标对齐**的（GlassShader 用 `panelScreen − bd.screenRect` 采样），
      //       位置变了**不会错位**，只会越界 clamp；
      //     · 新图由 FollowBackdrop 以"到达即替换"的方式换上，中间不需要空窗。
      //     只有旧图与当前面板**完全不相交**（换屏 / 被拖到另一块屏）时才真的留不住。
      RECT overlap{};
      if (!IntersectRect(&overlap, &backdropRect_, &pn)) {
        backdropCur_.reset();
        ++backdropDrops_;      // KI-229：观测（探针断言用；正常拖动应当恒为 0）
      }
    }
  }
  if (geomChanged) prewarmTried_ = false;
  if (backdropToken_ || backdropCur_ || prewarmTried_) return;

  RECT travel = rect();
  travel.left = std::min({travel.left, layout_.widget.left, pn.left});
  travel.top = std::min({travel.top, layout_.widget.top, pn.top});
  travel.right = std::max({travel.right, layout_.widget.right, pn.right});
  travel.bottom = std::max({travel.bottom, layout_.widget.bottom, pn.bottom});
  prewarmTried_ = true;
  prewarmPanelRect_ = pn;
  StartBackdropCapture(travel, true);
}

void FolderWindow::StartBackdropCapture(const RECT& travelScreen, bool oneShot, bool force) {
  // ============================================================================
  // D67（2026-10-23，用户裁定「恢复读屏，要可调背景模糊」）——**推翻 D63 的 early-return**。
  //
  // 为什么改回来（用户原话：「iOS 样式的液态玻璃感，要透明，可以自己调节背景模糊度」）：
  //   D63 取消读屏后，玻璃是"半透明纸"+ 边缘镜面环 —— 看得见背后，但背后**是清晰的**，
  //   所以"模糊"这个旋钮根本不存在。而 iOS 的"透明"是「背后先糊/掰弯再填进玻璃体」，
  //   模糊量为 0 时才等于 D63 那个形态。⇒ 要满足"可调"，必须重新读屏，没有第二条路
  //   （Windows 不给分层窗 backdrop-filter；系统 Mica/Acrylic 与 squircle + ULW 不兼容）。
  //
  // 保留 D63 的**全部成果**，不为读屏再交一次学费：
  //   · 只订阅"整段动画行程的外接矩形"、无订阅者即释放 duplication、30fps 上限、
  //     只按包围盒拷、不落盘 —— 见 `CaptureService.h`；
  //   · HDR scrgb→sRGB OETF 已在 B7a-1 修好（`CaptureReadPixel` 有 4 条纯函数断言守着）；
  //   · 静态桌面必须帧泵（挂件被 WDA 排除，自己移动不产生新帧）；
  //   · 参数只在这里定：模糊半径来自 `theme::FrostForBlur`（**唯一换算点**）。
  //
  // D71（2026-10-23，用户裁定「只保留玻璃的透明感」）——**再次停用读屏**，恢复 D63 形态。
  //   理由（用户原话：「背景依旧有问题，为什么要加背景这个东西」）：模糊 = 必须读屏，
  //   而读屏带来整条问题链（陈旧背板/拖动跟随/帧泵/WDA 排除/不透明体）。用户最终取舍：
  //   透明感（alpha 直接透）> 模糊感（读屏烘焙）。玻璃的透镜带/镜面环/内阴影都不需要背板，
  //   全部保留；`hasBg=false` 路径走 tint.baseAlpha（≈0.42）的透明玻璃。
  //   ⚠ 恢复方法 = 删掉下面这个 return（整条链路原样保留：Legacy / FollowBackdrop /
  //     SetBackdropBlur / FrostForBlur / RequestPump，D67→D70 的学费没有白交）。
  // ============================================================================
  // D74（2026-10-25，用户明确要求）：**产品必须在任何截图/录屏下可见**。
  //   可见性与读屏背板在同一个窗口上互斥：
  //     · 要读到"面板背后的真实桌面"，就必须把自己从桌面复制里排除（WDA）；
  //     · 一旦排除，用户的截图/录屏/远程桌面里这个窗口就消失了（D63/D67 都踩过）。
  //   用户选择可见性 ⇒ 产品**不再读屏**：抓帧服务仍保留给探针/未来，但产品侧不订阅。
  //   DComp 模式也走这条短路，玻璃退回 `hasBg=false` 的透明/边光路径（D71 形态）。
  //   ⚠ 恢复读屏 = 先解决"窗口不依赖 WDA 也能拿到背后背景"（本机没有可行 API），
  //     否则就是拿可见性换模糊，不能只删这个 return。
  // ============================================================================
  // ---- D77 / D77b（2026-10-25）：桌面宿主快照背板（**异步**）----
  //   抓 `Progman`（或壁纸 WorkerW）的快照 —— 它只画「壁纸 + 图标」，**不含本窗口**，
  //   因此不需要 WDA_EXCLUDEFROMCAPTURE，D74 的"截图必须可见"依然成立。
  //   ⚠ 抓一次 = PrintWindow(全屏) + 9MB 拷贝 + 裁剪模糊 = **40–55ms**。
  //     同步放在展开路径里会把「展开时长 ≈500ms」打成 **358ms**（下界 375 ⇒ 红）、
  //     帧数 24→20（实测 A/B）。所以这里**只投请求**，抓帧在工作线程里做，
  //     完成后投 kBackdropMsg，UI 线程 Take() 再重画。
  {
    RECT want = travelScreen;
    const int margin = DipToPx(18, dpi_);   // 与 DDA 路径同一口径：位移一律向内采样
    want.left -= margin;
    want.top -= margin;
    want.right += margin;
    want.bottom += margin;

    // 已有背板**完全覆盖**请求区 ⇒ 复用（覆盖判定，不是中心距：
    //   中心距判据会让"预热的小图"被展开态复用 ⇒ 面板右下角越界 clamp 拉丝）。
    if (!force) {
      std::lock_guard<std::mutex> lk(backdropMu_);
      if (backdropCur_ && backdropRect_.right > backdropRect_.left &&
          backdropRect_.left <= want.left && backdropRect_.top <= want.top &&
          backdropRect_.right >= want.right && backdropRect_.bottom >= want.bottom) {
        return;
      }
    }
    if (!desktopSvc_) return;                       // 线程起不来 ⇒ 保底形态
    if (desktopSvc_->pending()) return;             // 上一张还没回来，不排队
    // ---- 节流（**force 也不绕**）----
    //   拖动时 WM_MOUSEMOVE 很密；缓存命中的裁剪虽然只有 2ms，但每条消息都请求会
    //   把日志写穿（实测一次拖动刷几百行）。120ms ≈ 8 次/秒，肉眼足够连续。
    const double nowMs = anim_.Now();
    if (nowMs - lastShotRequestMs_ < 120.0) return;
    lastShotRequestMs_ = nowMs;
    // ---- 动画期间**不请求**（2026-10-26 复测后定稿）----
    //   即使命中缓存（裁剪 2–3ms）也不划算：结果会投一条 kBackdropMsg，让 UI 线程在
    //   动画中多出一次整幅重绘 + 玻璃贴图失效重算 ⇒ 实测帧数 24 → 17~19。
    //   展开用的是预热那张（覆盖整个行程），位置变了由**落定后**的 RefreshBackdropWhenIdle 补。
    if (anim_.running()) return;

    // σ 来自唯一换算点；饱和度统一交由 GlassShader 在线性光空间单次处理（避免背板与着色器重复饱和）。
    const theme::Frost frost = theme::FrostForBlur((float)backdropBlur_);
    desktopSvc_->Request(want, frost.blurSigmaDip, 1.0f, dpi_);
    // 请求区记账（拖动跟随的"已请求区"覆盖判定用）
    backdropWantRect_ = want;
    hasBackdropWant_ = true;
    Log::Info(L"D77b: 请求宿主快照 " + std::to_wstring(want.right - want.left) + L"x" +
              std::to_wstring(want.bottom - want.top) + L" σ=" +
              std::to_wstring(frost.blurSigmaDip) + L"DIP" + (oneShot ? L"（预热）" : L""));
  }

  (void)travelScreen;
  (void)oneShot;
  return;
}

void FolderWindow::StartBackdropCaptureLegacy(const RECT& travelScreen, bool oneShot) {
  // D63 的"取消读屏"短路已按 D67 移除；下面的 body 是 B7a-2 的实现，原样复用。
  if (!capture_ || backdropToken_ || !hwnd_) return;
  prewarmOnly_ = oneShot;
  RECT r = travelScreen;
  const int margin = DipToPx(18, dpi_);   // bezel 14 + 余量（位移一律向内采样，不需要更大）
  r.left -= margin;
  r.top -= margin;
  r.right += margin;
  r.bottom += margin;
  GlassParams gp = GlassParamsForStrength(glassStrength_);
  gp.dpi = dpi_;
  // iOS 26（2026-10-22）：抓帧线程只负责"中心磨砂"这一层 —— 参数取 Theme，
  //   不再用 Material 的 soft 预设（0.32px 几乎等于不模糊，白字在花壁纸上会糊）。
  //   饱和度改由 GlassShader 在折射之后做（顺序：blur → 折射 → saturate），这里置 1 免得做两遍。
  // D67：模糊半径来自**唯一换算点** `theme::FrostForBlur`（0–1 → σ DIP）。
  //   ⚠ 这里曾经写死 `DefaultLook().frost.blurSigmaDip`（= 0.6 DIP）——
  //     那是"几乎没有模糊"，等于 D63 之后玻璃里没有模糊可言。滑块要从这里进。
  gp.blur = theme::FrostForBlur((float)backdropBlur_).blurSigmaDip;
  gp.saturation = 1.0f;
  // ---- C 段（2026-10-22）：折射强度不再"写而不读" ----
  //   映射在 `GlassParamsForStrength`（UI-v8 §5 的唯一换算点，`--test-material` 有数值断言）。

  // ---- 2026-10-22 iOS 26：抓帧线程**只做模糊**，折射交给渲染器侧的 GlassShader ----
  //   为什么把折射从这一层删掉：透镜位移必须按"这块玻璃的精确几何 + 每点法线"算，
  //   而几何（面板矩形/圆角/形变进度）只有渲染器在出图那一刻知道。
  //   在抓帧线程按订阅区域算一遍，等于让几何在两处各算一份（KI-102 同族），
  //   且渲染器再折射一次会让边缘被掰两次（观感：折射带翻倍、发虚）。
  //   ⇒ 这里只留 PrepareBackdrop（blur + saturation），是 GlassShader 的输入。
  // 同一位置再次展开：复用上一帧，避免"面板先是一块灰、~100ms 后背板突然出现"的突变。
  //   ⚠ 位置变了必须作废（KI-212/213）：否则新位置会先画上一处桌面的玻璃。
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    if (backdropCur_ && backdropRect_.right > backdropRect_.left) {
      const int dx = (backdropRect_.left + backdropRect_.right) / 2 - (r.left + r.right) / 2;
      const int dy = (backdropRect_.top + backdropRect_.bottom) / 2 - (r.top + r.bottom) / 2;
      if (dx * dx + dy * dy > 40 * 40) backdropCur_.reset();   // 位置变了 ⇒ 旧背板作废
    }
  }
  std::wstring err;
  backdropToken_ = capture_->Subscribe(
      r,
      [this, gp](const CaptureFrame& f) {
        if (!f.bgra || f.w <= 0 || f.h <= 0 || f.stride < f.w * 4) return;
        // ⚠ 这是**抓帧线程**：只做纯 CPU 计算 + 换缓冲 + 投消息，绝不碰 D2D / 窗口
        std::vector<uint8_t> out;
        if (!PrepareBackdrop(f.bgra, f.w, f.h, f.stride, gp, &out)) return;
        auto buf = std::make_shared<std::vector<uint8_t>>(std::move(out));
        uint64_t seq = 0;
        {
          std::lock_guard<std::mutex> lk(backdropMu_);
          backdropCur_ = std::move(buf);
          backdropRect_ = f.regionPx;
          backdropW_ = f.w;
          backdropH_ = f.h;
          seq = ++backdropSeq_;
        }
        if (seq == 1) {
          Log::Info(L"B7a-2: 首帧背板 " + std::to_wstring(f.w) + L"x" + std::to_wstring(f.h) +
                    L" fmt=" + std::to_wstring((int)f.format) + L"（模糊就绪，折射由 GlassShader 做）");
        }
        if (hwnd_) PostMessageW(hwnd_, kBackdropMsg, 0, 0);
      },
      &err);
  if (!backdropToken_) {
    Log::Warn(L"B7a-2: 背板订阅失败（材质退化为保底）: " + err);
    prewarmOnly_ = false;
    prewarmTried_ = false;
  } else {
    // D74（2026-10-25）：**不再设置 WDA_EXCLUDEFROMCAPTURE**。产品必须始终可被
    //   截图/录屏/远程桌面拍到；抓帧背板已停用（见 StartBackdropCapture 的 D74 短路）。
    backdropWantRect_ = r;          // D70：拖动跟随的覆盖判定基准
    hasBackdropWant_ = true;
    Log::Info(L"B7a-2: 背板订阅 " + std::to_wstring(r.right - r.left) + L"x" +
              std::to_wstring(r.bottom - r.top) + L" σ=" + std::to_wstring(gp.blur) +
              L"DIP blur=" + std::to_wstring(backdropBlur_));
  }
}

void FolderWindow::StopBackdropCapture() {
  if (capture_ && backdropToken_) capture_->Unsubscribe(backdropToken_);
  backdropToken_ = 0;
  hasBackdropWant_ = false;       // D70
  // D74：产品从不设置 WDA，这里不需要恢复（保留注释避免以后又加回来）。
  // ⚠ 刻意**不清** backdropCur_：同位置再次展开可立即复用（消除背板晚到的突变）。
  //   位置变化时由 StartBackdropCapture 的中心距判据作废旧背板。
}

bool FolderWindow::TakeBackdropIfReady(bool* unchanged) {
  if (unchanged) *unchanged = false;
  if (!desktopSvc_) return false;
  DesktopBackdropResult r;
  if (!desktopSvc_->Take(&r)) return false;
  // 相同快照也已完成刷新，不能立刻再次请求。位置变化仍需重新计算折射坐标。
  lastRefreshMs_ = anim_.Now();
  {
    std::lock_guard<std::mutex> lk(backdropMu_);
    const bool sharpSame =
        (!backdropSharpCur_ && r.sharpBgra.empty()) ||
        (backdropSharpCur_ && backdropSharpW_ == r.sharpW && backdropSharpH_ == r.sharpH &&
         *backdropSharpCur_ == r.sharpBgra);
    if (backdropCur_ && backdropW_ == r.w && backdropH_ == r.h &&
        EqualRect(&backdropRect_, &r.screenRect) && *backdropCur_ == r.bgra && sharpSame) {
      if (unchanged) *unchanged = true;
      return true;
    }
    backdropCur_ = std::make_shared<std::vector<uint8_t>>(std::move(r.bgra));
    backdropRect_ = r.screenRect;
    backdropW_ = r.w;
    backdropH_ = r.h;
    if (!r.sharpBgra.empty() && r.sharpW > 0 && r.sharpH > 0) {
      backdropSharpCur_ = std::make_shared<std::vector<uint8_t>>(std::move(r.sharpBgra));
      backdropSharpW_ = r.sharpW;
      backdropSharpH_ = r.sharpH;
    } else {
      backdropSharpCur_.reset();
      backdropSharpW_ = 0;
      backdropSharpH_ = 0;
    }
    ++backdropSeq_;
  }
  Log::Info(L"D77b: 背板就绪 " + std::to_wstring(r.w) + L"x" + std::to_wstring(r.h) +
            L" host=" + r.hostKind + L" 耗时=" + std::to_wstring((int)desktopSvc_->lastMs()) +
            L"ms 全屏抓=" + std::to_wstring((int)desktopSvc_->fullCaptures()) + L" 命中缓存=" +
            std::to_wstring((int)desktopSvc_->fullHits()) + L" 丢弃=" +
            std::to_wstring((int)desktopSvc_->dropped()));
  return true;
}

// ---- D77（2026-10-25）：**静止时**补抓背板 ----
//   为什么要有这一步：抓一次宿主快照 40–55ms，绝不能落在动画里（见 StartBackdropCapture 的
//   硬规矩）。而"第一次展开"可能还没预热过（程序刚起、用户立刻点开）⇒ 动画结束后补抓一张，
//   下一帧（kBackdropMsg 触发重绘）玻璃就有背景了。
//   只有一个"覆盖面板就没必要重抓"的判据，避免每次展开都花 40ms。
void FolderWindow::RefreshBackdropWhenIdle() {
  if (anim_.running() || !expanded_) return;
  if (layout_.panel.right <= layout_.panel.left) return;
  // 4s 节流：陈旧刷新的目的是"壁纸/图标变了能自愈"，不需要更密（每次仍是一次全屏 PrintWindow）。
  const double nowMs = anim_.Now();
  if (nowMs - lastRefreshMs_ < 4000.0) {
    std::lock_guard<std::mutex> lk(backdropMu_);
    RECT covered{};
    if (backdropCur_ && IntersectRect(&covered, &backdropRect_, &layout_.panel) &&
        EqualRect(&covered, &layout_.panel)) return;
  }
  lastRefreshMs_ = nowMs;
  // force=true：不看"已覆盖"，因为这一类就是为了内容变了才重抓
  StartBackdropCapture(layout_.panel, true, true);
}

}  // namespace mf
