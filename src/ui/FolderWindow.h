#pragma once
// MacFolder · ui/FolderWindow.h
// B1：空白圆角分层窗口（96×96 DIP）+ 钉底尝试 + 位置写入最小配置。
// B4 切片 3：接入 **LayoutEngine + Renderer** —— 窗口按包围盒真实改变尺寸、内容由渲染器出。
//
// 规格见设计-v4 §7.6：WS_POPUP + WS_EX_LAYERED|TOOLWINDOW|NOACTIVATE；不用 WS_EX_TRANSPARENT。
// 命中表自绘（不用子窗口）；"面板外点击收起"用 SetCapture（§7.6 允许的两条路之一）。
//
// 依赖方向刻意保持单向：FolderWindow **不认识**条目模型的细节 ——
// 图标由调用方通过 IconResolver 注入（B4 先手工喂真实图标，B6 再接配置层）。

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "b5/DropPolicy.h"
#include "b5/ItemModel.h"
#include "ui/Animator.h"
#include "ui/BubbleWindow.h"       // B7b-3b/3c：自绘气泡（tooltip / 操作反馈）
#include "ui/CompositionHost.h"   // D64：DComp 呈现层
#include "ui/DesktopBackdropService.h"   // D77b：宿主快照（异步）
#include "ui/GpuGlass.h"           // G4：GPU 玻璃（直渲 DComp surface）
#include "ui/LayoutEngine.h"
#include "ui/Material.h"
#include "ui/Renderer.h"

#include "ui/FolderWindow/InteractionState.h"
#include "ui/FolderWindow/FrameState.h"

namespace mf {

struct FolderConfig;
namespace b5 {
class DropCopyService;
struct ItemStorage;
class UndoStack;
class UndoBackups;
class DropTarget;
struct DropHost;
}

class CaptureService;   // B7a-2：抓帧服务（SetCaptureService 注入）

class FolderWindow {
 public:
  FolderWindow();
  ~FolderWindow();

 public:  // ---- G2（2026-10-23）：DComp 呈现层实验开关（`--dcomp`），**默认关（走 ULW）** ----
  //   为什么默认关：DComp 提交段 +1.5ms 把自走循环的工作时长顶过 8.3ms 合成边界，
  //   D54 平滑度实测抖动 3% 上界 → 57%、节拍 90fps → 52fps（数据见 known-issues §73）。
  //   ULW 时代的中位数 9.7ms 本来就贴着 9.6ms 门限 —— 节拍系统需要一次专门的
  //   DComp 原生改造（Commit 语义与 DwmFlush 的配帧关系），不是顺手能修的。
  static void EnableDCompPresentation(bool on) { sDCompEnabled_ = on; }
  static bool DCompPresentationEnabled() { return sDCompEnabled_; }
  static bool sDCompEnabled_;
 public:
  // ---- B4k（D23 · 2026-10-15，用户截图诉求）收起态尺寸语义（取代 B4j 的"格口=块"）----
  //   · **块**（用户看得见的圆角玻璃块）= 桌面图标**图形**尺寸：注册表 IconSize
  //     （16/32/48/96 px@96dpi），失败回退 48 DIP —— QueryDesktopIconGraphicSizePx。
  //   · **锚点/吸附格** = 桌面格口 min(cx,cy)（B4i/B4j 语义，吸附步长不变）。
  //   · 块下方显示**标签**（config.label，默认「文件夹」），仅显示、不参与命中。
  //   kDipSize 仍作 B4j 格口查询的回退常量（D22 决策保留）。
  static constexpr int kDipSize = 96;

  // 图标解析器：条目路径 → 本地 PNG 路径（空串 = 取不到，渲染器画"缺图标"占位）
  using IconResolver = std::function<std::wstring(const std::wstring& entryPath)>;

  struct Item {
    std::wstring name;       // 显示名（渲染器负责两行末尾截断，D5）
    std::wstring entryPath;  // 条目路径（交给 IconResolver）
    bool missing = false;    // A7：失效条目（灰显 + 徽标）
    // B7b-3（F7）：被跟踪的 exe 文件名（小写；空 = **永不显示**指示点）。
    //   留空时由 `SetItems` 按 `ProcessWatcher::TrackableExeName` 自动填 ——
    //   夹具可显式给一个假名字来测"指示点会不会亮"，不必真的起进程。
    std::wstring trackExe;
  };

  bool Create(HINSTANCE hInst, int x, int y);
  void Destroy();

  // B4k：设置/更新收起态标签（空 = 不显示）。更新后立即重排重绘。
  void SetLabel(const std::wstring& label);
  const std::wstring& label() const { return label_; }

  // ---- B7a-2 C（2026-10-22）：折射强度（settings.glassStrength，0–1）----
  //   映射（UI-v8 §5）：n = 1.20 + s×0.60、bezelWidth = 8 + s×20 DIP。
  //   改动后**若面板正展开**，立即重订阅抓帧（位移场按新参数重建），否则下次展开生效。
  void SetGlassStrength(double s);
  double glassStrength() const { return glassStrength_; }

  // ---- D67（2026-10-23）：背景模糊度（settings.backdropBlur，0–1）----
  //   换算点只有一处：`theme::FrostForBlur`（0 → 清晰、1 → σ12 DIP）。
  //   它直接决定**抓帧线程**的模糊半径（`PrepareBackdrop` 在后台线程跑），
  //   所以改它必须重订阅（旧订阅的回调里捕获的是旧 σ），而不是只改一个渲染参数。
  void SetBackdropBlur(double b);
  // G4：GPU 玻璃观感滑块。改值后静止态下一帧直接生效（不需要重订阅抓帧）。
  void SetGlassOpacity(double v);
  void SetVeilStrength(double v);
  double backdropBlur() const { return backdropBlur_; }

  // ---- B7b-1（2026-10-24）：主题（settings.theme：dark / light / auto）----
  //   `settings.theme` 自 B6b 起一直「写而不读」（面板上写着"待 B7b"）。本轮把它转成消费方：
  //   - **只改"画在玻璃上的内容色"**（条目名 / 缺图标兜底 / 空态），不动玻璃令牌；
  //   - `auto` 读系统 `AppsUseLightTheme`（系统查询放在本类，`Theme.cpp` 保持零 Windows 依赖）；
  //   - 收起态块下方标签**不跟随**（它画在桌面壁纸上，与系统桌面图标标签同口径）。
  //   改值后下一帧生效（纯渲染参数，无需重订阅抓帧）。
  void SetThemeMode(const std::wstring& mode);
  bool contentDark() const { return contentDark_; }

  // ---- D70（2026-10-23）：拖动时让背板订阅区**跟着窗口走** ----
  //   ⚠ D74（2026-10-25）：产品已停用读屏背板，本函数在产品路径不再被调用；
  //     保留实现给探针/未来（但恢复时必须先解决“窗口可见 vs 自排除”的互斥）。
  //   旧口径只按"展开行程"订一次；拖出该矩形后采样越界被 clamp 成拉丝错位，
  //   且挂件被 WDA 排除、桌面静止 ⇒ duplication 不送帧，背板永远追不上（用户实测"拖动跳变"）。
  //   覆盖判定按"已请求区域"（含提前量），天然节流；挪完矩形必须 RequestPump 逼一帧。
  void FollowBackdrop();
  RECT backdropWantRect_{};      // 最近一次请求的订阅区域（屏幕 px，含提前量）
  bool hasBackdropWant_ = false;

  HWND hwnd() const { return hwnd_; }
  bool visible() const { return show_; }

  // 位置持久化（positions 映射 + lastMonitor）
  //   B6：改吃 `FolderConfig*`（多文件夹后每个窗口绑定自己的那一份配置；
  //   再传整份 ConfigStore 会让两个窗口互相覆盖位置）。
  void SavePosition(FolderConfig* folder) const;
  void RestorePosition(const FolderConfig& folder);
  // 2026-11-01：把窗口移到屏幕坐标 (x,y)。只移不重排（尺寸不变），并把它记为"用户放置"的
  //   锚点（绕过 selfMoving_ 的守卫）。用途：新建文件夹时把初始位置夹进工作区。
  void MoveTo(int x, int y);

  // ---- B4 切片 3：网格 / 条目 / 展开收起 ----
  void SetIconResolver(IconResolver r) { iconResolver_ = std::move(r); }
  void SetGrid(GridSpec g, bool animate = false);
  void SetItems(std::vector<Item> items);
  // ⚠ 2026-10-15（D29）：**展开方向概念已整体删除** —— 面板不再"朝某一侧展开"，
  //   而是以块中心为中心**对称放大**（用户口径：像手机打开 App 那样）。
  //   随之删除：`ExpandDir` / `SetExpandDir` / `kDefaultExpandDir` / `--expand` CLI。
  bool SetExpanded(bool on);   // 返回"状态是否改变"（false = 已是该状态）
  // 固定模式：大玻璃面板常驻桌面层（不置顶、不拦截窗外点击、不抢焦点、空白区拖动移动）。
  //   可在 Create() 前调用以无动画直接以大面板建窗，也可在运行中随时切换。
  bool SetFixedMode(bool on, bool immediate = false);
  bool fixedMode() const { return fixedMode_; }
  void FocusForHotkey();
  void SetPositionCommittedHook(std::function<void()> hook) { positionCommitted_ = std::move(hook); }
  // 2026-10-31：切换时记时刻 —— 动画期"再点一下块"若落在 350ms 内视为双击第二击，
  //   必须吞掉（否则双击图标 = 展开又收回）。记录点必须在**所有**切换入口上，
  //   故写在 ToggleExpand 里（SetExpanded 的直接调用方是探针/热键，不参与双击语义）。
  void ToggleExpand();
  bool expanded() const { return expanded_; }
  bool SetPage(int page);      // 越界收窄；返回是否改变
  int page() const { return currentPage_; }
  int pageCount() const { return layout_.pageCount; }

  // ---- B7b-2（2026-10-24）：悬停 / 按压（只读探针接口）----
  //   产品侧由 WM_MOUSEMOVE / WM_LBUTTONDOWN/UP / WM_MOUSELEAVE 驱动，渲染器只负责画。
  //   为什么给探针读：悬停是"鼠标消息 → 命中表 → 渲染输入"三跳，任何一跳漏了都看不出来
  //   （像素断言能证明"画了高光"，但证明不了"鼠标移上去会亮"）。
#ifdef MF_WITH_PROBES
  int hoverIndexForTest() const { return hoverIndex_; }
  int pressIndexForTest() const { return pressIndex_; }
#endif

  // ---- B7b-3（F7）：运行中指示点 ----
  //   判定口径在 `ProcessWatcher`（exe 按文件名 / .lnk 解析目标 / 文档与 URL 不显示）；
  //   本类只负责"什么时候刷新"与"把结果填进渲染输入"。
  //   **刷新时机**（UI-v8 §11.2）：展开时立刻枚举一次 + 每 2s 轮询；收起即停（静止不占 CPU）。
  void SetRunningSet(std::set<std::wstring> runningExeNames);   // 探针/产品共用
  int RunningCount() const;
  int RefreshRunningNow();          // 共用 1500ms 内的进程快照，返回在跑的条目数
#ifdef MF_WITH_PROBES
  bool processPollingForTest() const { return processPolling_; }
  int runningCountForTest() const { return RunningCount(); }
  // 探针直接喂一个**客户区坐标**（避免夹具自己算屏幕坐标，坐标系弄错会假红/假绿）
  void HoverAtForTest(POINT clientPt) { UpdateHover(clientPt); }
#endif

  // 命中测试（设计-v4 §7.6：自绘命中表，不用子窗口）
  enum class HitPart { None, IconTile, Panel, Cell };
  // ⚠ 2026-10-18（KI-187）：**布局口径** —— 认出"落在玻璃形状上"，**不**据「窗口矩形」判定。
  //   为什么不能再用窗口矩形：展开态窗口 = 面板包围盒，而面板是**圆角玻璃**；四个角与
  //   （收起端 clamp 时）面板以外的留白里，点下去看到的是下层窗口，按矩形口径却算"我们"⇒
  //   用户点桌面上的东西，面板先收起（用户上报的"上面有东西也照样缩小"）。
  //   现行规则（用户 2026-10-18 选定 A 档）：
  //     · 收起判据 = **可见玻璃面板之外**：圆角外侧 / 面板与窗口之间的留白 /（若面板被 clamp
  //       到窗口之外）窗口内但不在面板内的点。
  //     · **不做点击穿透**（HTTRANSPARENT）：那几个点在视觉上属于面板，点击只有"收起"一个动作。
  HitPart HitTestPart(POINT ptScreen, int* cellIndex = nullptr) const;
  bool HitTest(POINT ptScreen) const;
  // KI-187 探针判据：某点是否落在**可见面板**的圆角区域内（矩形 ∩ 圆角）。
  //   走产品同一个 PanelShape::contains —— 不另写一份（KI-102 纪律）：
  //   探针传入"面板 ∩ 窗口"（与 RebuildPanelShape 的 box 同一口径），本函数只加圆角那一层。
#ifdef MF_WITH_PROBES
  static bool PanelContainsForTest(const RECT& panelInsideWindow, UINT dpi, POINT pt);
  int PanelRadiusPxForTest() const;
#endif
  RECT GlassRect() const;
  // KI-187 探针诊断：某点为何命中/未命中（只读，供判定表的诊断列）。
  //   ⚠⚠ 2026-10-18 实测踩过的坑（改这里前必读）：
  //     这一版**不要**给成员写默认初始化（`RECT box{};` / `int k = 0;`）—— 实测那样写时
  //     同对象的 box / k 被清零（现象：面板空白/角落命中全变 None，并多出 4 条红）。
  //     也**不要**在本类里重复定义第二个同名 struct（C2011）。定义与用法都只此一处。
  struct HitTrace {
    RECT win;
    RECT glass;
    bool onGlass;
    bool shapeActive;
    int radPx;
    RECT box;
    int k;
  };
#ifdef MF_WITH_PROBES
  HitTrace HitTraceForTest(POINT ptScreen) const;
#endif

  // 供探针用：当前矩形（屏幕坐标）
  RECT rect() const;

  // 立即按当前状态重排 + 重绘（探针 / 自检 / 任何不走消息循环的调用方）
  // ---- 2026-10-31：拖动路径允许**跳过内容重绘** ----
  //   `skipContentIfUnchanged = true` 时，若"窗口尺寸 + 面板相对窗口的偏移"与上一帧出图时
  //   完全相同（且没有背板快照 ⇒ 玻璃内容与屏幕位置无关），就只移动窗口、不重跑
  //   Renderer + UpdateLayeredWindow。理由见实现处注释（拖动卡顿的主因）。
  //   默认 false ⇒ 所有既有调用点（含探针）行为逐值不变。
  void RelayoutAndRedraw(bool skipContentIfUnchanged = false);

  // ---- B4 切片 4：动画 + 键盘 ----
  // 推进一帧动画；返回本帧是否真的重绘了（false = 动画已结束/无动画）
  bool TickAnimation();
  bool animating() const { return anim_.running(); }
  // 键盘（设计-v4 §3 键盘行；原 A21 并入本批自检）
  //   Esc=收起；1-9=启动当前页第 N 项；PageUp/PageDown 或 ←/→=翻页；Enter=启动聚焦项
  void OnKeyDown(WPARAM vk);
  // 聚焦项（Enter 用）；-1 = 无聚焦
  int focusedCell() const { return focusedCell_; }
  void SetFocusedCell(int idx) { focusedCell_ = idx; }
  // 最近一次"启动某条目"的下标（探针断言键盘 1-9/Enter 用）；-1 = 无
  int lastActivatedCell() const { return lastActivated_; }
  // 帧时统计（A3）：探针/自检用；ResetFrameStats() 清零
  void ResetFrameStats();
  long long framesInWindow() const;
  long long overBudgetFrames() const;
  double maxFrameMs() const;
  // 平均帧耗时 / 平均帧间隔（B7c：判"帧数被什么限制"——计算量还是唤醒节拍）
  double avgFrameMs() const;
  double avgFrameIntervalMs() const;
  // 帧间隔统计（相邻两帧**起点**之差）—— 用于实测 DwmFlush 是否真的在等垂直同步：
  //   若有效，最大间隔应稳定在刷新周期附近；若无效，它与 maxFrameMs 同量级。见 TickAnimation 注释。
  void ResetFrameIntervalStats();
  double maxFrameIntervalMs() const;

  // D54: raw intervals and progress for pacing diagnostics (see Diagnostics.cpp).
  struct FrameSample {
    double intervalMs;   // 与本帧上一帧的**起点**间隔（首帧记 0）
    double progress;     // 本帧动画进度（弹簧值，可能 >1 = 过冲上屏）
  };
  static constexpr int kMaxFrameSamples = 512;   // 120Hz × 500ms 只需 60；512 是安全余量
  int frameSampleCount() const;
  FrameSample frameSample(int i) const;
#ifdef MF_WITH_PROBES
  int timerWakeDrivesForTest() const;
  // 供探针：关掉 DwmFlush（做"有它 / 没它"的对照实测，而不是靠推断下结论）
  void SetDwmFlushDisabledForTest(bool off) { dwmFlushDisabled_ = off; }
  // 供探针：强制动画总开关（验证"显示动画关闭 ⇒ 时长归零、直接落终态"）
  Animator& animatorForTest() { return anim_; }
#endif

  // ---- --force-anim（2026-10-15）：强制播放动画，忽略系统「动画效果」总开关 ----
  // 用途：本机 SPI_GETCLIENTAREAANIMATION=0（用户关了系统动画），默认永远看不到动画，
  //   调试观感时会误以为"动画没实现"。此开关只覆盖 Animator 的总开关，不改系统设置。
  void SetForceAnimations(bool on) { anim_.SetAnimationsEnabledForTest(on); }

  // ---- 展开/收起：逐帧窗口生长（2026-10-15 · 用户口径"窗口由小变大"）----
  // 与旧的"内容缩放"（Renderer 绕面板中心 SetTransform）不同：这里每帧真的改**窗口矩形**，
  //   使其从「收起态包围盒」连续插值到「展开包围盒」。
  //
  // ⚠⚠ 口径修正（用户试用后明确）：**不是"固定一个角向对角打开"，而是"缓缓铺开"**。
  //   前一版把块的某一个角钉死 ⇒ 观感是"朝一边掀开"，已被用户否决。
  //   现为**中心铺开**：尺寸插值的同时**中心也从起点中心平移到终点中心**，
  //   四条边都在动，容器围绕自身缓缓涨开。
  //   （中心必须漂移：面板按契约在块右下方，中心若钉死在块中心，终态窗口无法与
  //     "锚点∪面板"包围盒重合，会把面板露在外面。）
  //
  // ⚠ 与 LayoutEngine 的分工**不变**：面板/包围盒的最终矩形仍由引擎算（含避让/clamp/翻转），
  //   本函数只决定"从哪开始长、中途长成什么样" ⇒ 引擎契约与既有断言不受影响。
  static RECT GrowRect(double p, RECT from, RECT to);
  // ---- D59：GrowRect 的**浮点内核**（精确小数几何，单一真源）----
  //   渲染器按它画内容/容器（亚像素），`GrowRect` 只是它的"向外取整"外壳（窗口必须是整数）。
  //   两者必须同源：端点逐值相等（p=0/1 直接是 from/to）、中途只差最后一步取整。
  static FloatRect GrowRectF(double p, RECT from, RECT to);
  // 动画进度 → 几何插值参数 t（0 = 收起端、1 = 展开端；收起方向在这里翻过来，单一实现）
  double AnimatedT(double progress) const;
  FloatRect AnimatedFloatRect(double progress) const;
  // 两端矩形：收起态包围盒 + **展开态包围盒**（后者在收起时取自缓存 `expandedWidgetRect_`）
  RECT WidgetEndpoints(RECT* collapsed, RECT* expanded) const;
  RECT AnimatedWidgetRect(double progress) const;
  // ---- D58：本段动画的**视觉行程**（px，最大边的尺寸变化量）----
  //   交给 `Animator::Start` 做"视觉位移判停"（每帧 ≤0.12px 且剩余 ≤1px 即停，dur 只作上限）。
  //   与 GrowRect 共用 `EndpointScale`（单一实现）；返回 0 = 端点异常 ⇒ 退回旧判据。
  double TravelPx() const;
  // 供探针：与产品**同一条路径**（照 SnapForTest/BlockSizeForTest 既有纪律，
  //   避免"钩子读缓存、产品走函数"导致的分叉 —— KI-102 同族弱断言）。
#ifdef MF_WITH_PROBES
  static RECT GrowRectForTest(double p, RECT from, RECT to) { return GrowRect(p, from, to); }
  static FloatRect GrowRectFForTest(double p, RECT from, RECT to);
  RECT AnimatedRectForTest(double p) const { return AnimatedWidgetRect(p); }
  FloatRect AnimatedFloatRectForTest(double p) const { return AnimatedFloatRect(p); }
  // 供探针：展开态包围盒缓存（收起动画的起点；见成员注释）
  RECT expandedWidgetRectForTest() const { return expandedWidgetRect_; }
  // 定序截图时动画器并未运行，需显式让 RenderToSurface 走"生长"路径（见其实现注释）
  void SetGrowAnimForTest(bool on) { growAnimForTest_ = on; }
#endif

  // 按指定动画进度渲染到内存缓冲（**不碰窗口、不抓屏**）—— 供 --test-expand 出定序截图。
  //   progress=1 → 终态；0..1 → 动画中间态。
  bool RenderToSurface(double expandProgress, RenderSurface* surface);

  // 供探针（KI-121/KI-124）：**上一次 RenderToSurface 那一帧**实际画了几个容器。
  //   直接转给 Renderer 的审计（记录点在真正绘制容器的调用处，不是另算一份）。
  //   ⚠ KI-177（D56）：`morphContainerGeomEqualForTest()` 已删除（两趟复合删除后恒为真，永远绿）。
#ifdef MF_WITH_PROBES
  int morphContainerDrawsForTest() const { return renderer_.morphContainerDrawsForTest(); }
  // D34：形变期"外框尺度 vs 内容尺度"审计（判"内外缩放是否同步"，见 Renderer.h 的 MorphScaleAudit）
  Renderer& rendererForTest() { return renderer_; }
  const Renderer& rendererForTest() const { return renderer_; }
  // 供探针（KI-128）：切换形变期**内容**的缩放模型，出"现状 / 等比内缩 / 等比裁切"三组真实帧做对照。
  //   产品默认 = Contain；这个钩子只被 --test-widget 使用。
  void SetMorphScaleForTest(RenderInput::MorphScale m) { morphScaleForTest_ = m; }
  RenderInput::MorphScale morphScaleForTest() const { return morphScaleForTest_; }
  // ⚠ KI-177（D56）：`SetMorphSingleContentForTest()` 已删除（两趟复合路径与其对照段落一并删除）。

  int paintHandledForTest() const;
  double lastPaintProgressForTest() const;
  bool paintDuringAnimForTest() const;
  double paintProgressDuringAnimForTest() const;
  int paintDuringAnimCountForTest() const;
  int paintSkippedDuringAnimForTest() const;
  // 投递一条 WM_PAINT（只投递、不注入系统输入；供探针在动画中途触发重绘路径）。
  bool PostPaintForTest() { return hwnd_ != nullptr && PostMessageW(hwnd_, WM_PAINT, 0, 0) != FALSE; }
#endif

  // ---- 测试钩子：强制进入 / 退出"捕获兜底"模式（仅供探针）----
  // 为什么需要它：兜底路径**只在真实激活被系统拒绝时**才生效（后台进程/前台锁）。
  //   探针进程里激活通常会成功，于是那条路**无法被确定性触发** ⇒ 若不为它留注入口，
  //   兜底分支就成了"写了但永远不会被测到"的死代码（比不写更糟：看起来覆盖了）。
  //   本钩子只改 captureFallback_ 这一个状态位，随后走**与产品完全相同**的
  //   SyncCapture / WM_CAPTURECHANGED 路径 —— 因此它测的仍是真实机制。
#ifdef MF_WITH_PROBES
  void SetCaptureFallbackForTest(bool on);
  bool captureHeldForTest() const { return captureHeld_; }
#endif

  // ---- 挂件本体拖动（B4 停等点补充；设计 §7.6 允许 SetCapture 路径，不用全局钩子）----
  // 为什么补：此前 WM_NCHITTEST 恒 HTCLIENT 且无鼠标移动处理 ⇒ **挂件完全动不了**
  //   （用户试用 B4 时当场发现），而 positions 持久化/避让/锚点全都白做了。
  // 语义：只有"图标块"能发起拖动（面板里的拖放是 B5 的 OLE，两套机制不混）；
  //   位移 ≤ 系统 SM_CXDRAG/SM_CYDRAG 阈值 → 仍算**点击**（抬起时才切换展开/收起）。
  bool dragging() const { return drag_.active && drag_.moved; }
  // 程序化拖动（探针用；等价于"按下→移动→抬起"，但不依赖真实光标）
  void DragBy(POINT screenDelta);

  // ---- B4i（v7 新增 · 验收 A25）：吸附的**可观测**入口（供探针）----
  // 为什么必须留这两个：
  //   ① 门禁 0 实测抓到一个真实盲区 —— 把"松手时吸附"从产品里删掉后，**所有既有断言仍全绿**
  //      （因为既有断言只测"位置变了没有"，不测"是否落在格点上"）。属 KI-088 同族第八次。
  //   ② 要让探针能断言"吸附真的发生了"，就得能拿到：
  //        · 当前锚点（lastPos_）——判断它是否落在格点上；
  //        · 本轮查询到的格步长 ——否则探针得自己去查桌面（会把系统状态耦合进判定）。
#ifdef MF_WITH_PROBES
  POINT anchorForTest() const { return lastPos_; }
  bool hasAnchorForTest() const { return hasLastPos_; }
  // 走**与产品完全相同**的吸附路径（SnapThenClamp），返回吸附结果但不改状态 ——
  //   这样探针既能断言"产品的吸附函数在当前步长下会给出什么"，
  //   又能与"松手后实际落在哪"对照（两者不一致 ⇒ 接线没接上）。
  POINT SnapForTest(POINT want) const;
  // 当前生效的格步长（产品查询缓存的结果；失败时是回退值）
  void GridStepForTest(int* cx, int* cy, bool* fromShell) const;

  // ---- D32：面板格边长真源（`LayoutInput.tileStepX/Y` 的**同一个**取值路径）----
  //   为什么必须与产品同路径（KI-102 教训）：若这里直接返回缓存成员，而产品在别处读另一个源，
  //   那么"接线被改坏"时断言仍看到旧值 ⇒ 门禁假绿。这里刻意**调用产品用的同一个函数**。
  //   返回 0 = 未采用格步（引擎走回退）。
  void TileStepForTest(int* px) const;

  // ---- KI-229（2026-10-27）：背板"断流"观测（用户上报「拖动小窗时玻璃背景闪动」）----
  //   为什么要两个计数：`drops` 是**原因**（谁把 backdropCur_ 作废了），`miss` 是**现象**
  //   （上一帧有背板、这一帧没有 ⇒ 用户看到的一次闪动）。只判 drops 会漏掉"别处又清了"，
  //   只判 miss 又看不出是谁清的 —— 两个都要。
  int backdropDropsForTest() const { return backdropDrops_; }
  int backdropMissFramesForTest() const { return backdropMissFrames_; }
  // 手里的背板是否还在、覆盖矩形有没有被改写（加锁读；非 const 因为要拿 mutex）
  bool hasBackdropForTest();
  RECT backdropRectForTest();
  // 装一张合成背板（纯色、覆盖面板四周 200 DIP）。给探针用：
  //   真实背板要 PrintWindow(Progman)（40–55ms 且依赖桌面状态），门禁里既慢又不确定；
  //   而"拖动期间不得作废/不得断流"是**纯逻辑**判据，塞一张假底图就能确定性地测。
  void SeedBackdropForTest();
  // 2026-10-31：清掉手里的背板（**不计入** backdropDrops_ —— 那是"产品路径作废"的计数，
  //   夹具主动清理不该污染它）。用途：验证"无背板时拖动可以只移窗口不重绘"。
  void ClearBackdropForTest();
#endif
  // 2026-10-31：拖动"只移不画"的命中次数（探针判"这条优化真的生效了"，而不是只写在注释里）
#ifdef MF_WITH_PROBES
  int earlyResizeCountForTest() const { return earlyResizeCount_; }
  int surfaceResizeCountForTest() const { return surfaceResizeCount_; }
#endif
#ifdef MF_WITH_PROBES
  int dragSkipRedrawCountForTest() const { return dragSkipRedrawCount_; }
#endif

  // 静止时必须为 0（A3 验收项；切片 4 的 Animator 靠它自证零重绘）
  long long frameCount() const { return frames_; }

  // ---- D54：DWM 合成刷新周期（ms；0 = 查询失败）----
  // 探针把"发帧节拍对不对"判在**本机真实刷新率**上，而不是把 120Hz 写死
  //   （60Hz 机器上正确的帧间隔是 16.67ms ⇒ 写死 120Hz 的断言在别的机器上永远红）。
  // 放在产品侧做**唯一实现**，探针不另写一份（KI-102 同族：两处各写一份必然分叉）。
#ifdef MF_WITH_PROBES
  static double CompositionRefreshPeriodMsForTest();
#endif
  // 当前布局（探针断言用）
  const LayoutResult& layout() const { return layout_; }

  // ---- B4j：挂件收起态**格口**边长（物理像素）—— 现为吸附基准（B4k 起不再是块尺寸）----
  // 真源 = QueryWidgetIconSizePx（桌面格口，用户方案 A）。
  // ⚠⚠ 2026-10-15 复检修正（KI-102，弱断言）：本钩子此前**直接返回缓存成员**
  //   collapsedPx_，而产品用的是 CollapsedPx()。两者在"产品路径被改坏、缓存未变"时
  //   **会分叉** ⇒ 断言看到的仍是旧值，破坏注入测不出来（门禁假绿同族）。
  //   现在改为**调用与产品完全相同的 CollapsedPx()**（照 SnapForTest 的既有纪律：
  //   "走与产品完全相同的路径"），于是任何绕过/篡改产品路径的行为都会被断言抓到。
#ifdef MF_WITH_PROBES
  int CollapsedSizeForTest(int* px, bool* fromShell) const {
    const int v = CollapsedPx();          // ← 产品同路径（不再是缓存成员）
    if (px) *px = v;
    if (fromShell) *fromShell = collapsedFromShell_;
    return v;
  }

  // ---- B4k：收起态**块**（图形）边长（物理像素）—— 用户看得见的圆角块尺寸 ----
  // 真源 = QueryDesktopIconGraphicSizePx（注册表 IconSize；失败回退 48 DIP）。
  // ⚠⚠ 同上（KI-102）：改为调用**产品同路径**的 BlockPx()，不再直接读 blockPx_ 缓存。
  int BlockSizeForTest(int* px, bool* fromRegistry) const {
    const int v = BlockPx();              // ← 产品同路径（不再是缓存成员）
    if (px) *px = v;
    if (fromRegistry) *fromRegistry = blockFromRegistry_;
    return v;
  }
#endif

  // 2026-12-20（工具链）：窗口类注册在 .cpp 的匿名命名空间里做（RegisterClassOnce 是自由函数），
  //   它要取 `WndProc` 的地址填 WNDCLASSEXW。`WndProc` 保持 private（外部不得直接当回调用），
  //   这里只暴露一个"取地址"的窄口。
  //   ⚠ 修前 .cpp 直接写 `&FolderWindow::WndProc` —— 那是**非法访问**（private 成员），
  //   旧工具链 MSVC 14.51 放过了它，VS 更新到 14.52 后报 C2248，整个工程编不过。
  static WNDPROC WndProcForRegister() { return &WndProc; }

 private:
  static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
  LRESULT OnMessage(UINT, WPARAM, LPARAM);

  void UpdateLayeredContent(double expandProgress, const POINT* destination = nullptr);
  void ApplyDpiForWindow();
  void BuildHitTable();

  // ---- D54：自走帧循环（一刷新一帧，`DwmFlush` 为节拍源）----
  //   为什么需要它／为什么循环里要泵消息／重入怎么防：见 FolderWindow.cpp 的实现注释。
  void RunAnimationFrameLoop();
  void PumpMessagesDuringAnimation();

  HWND hwnd_ = nullptr;
  HINSTANCE hInst_ = nullptr;
  bool show_ = false;
  UINT dpi_ = 96;

  // ---- B4j：收起态边长（物理像素）缓存；真源见 CollapsedSizeForTest 注释 ----
  //   mutable：CollapsedPx() 是 const 的惰性查询（只读路径也允许补一次缓存）。
  mutable int collapsedPx_ = 0;          // 0 = 尚未查询（Create/ApplyDpi 会填）
  mutable bool collapsedFromShell_ = false;

  // ---- B4k：收起态**块**（图形）边长缓存；真源见 BlockSizeForTest 注释 ----
  mutable int blockPx_ = 0;              // 0 = 尚未查询（Create/ApplyDpi 会填）
  mutable bool blockFromRegistry_ = false;

  // 收起态**格口**边长（px）：吸附基准。缓存缺失时当场查询一次。
  int CollapsedPx() const;
  // 收起态**块**（图形）边长（px）。同上，惰性查询。
  int BlockPx() const;

  // ---- D32：面板格边长（px，**方形** = min(桌面格步)）----
  //   真源 = DesktopGrid::QueryDesktopIconSpacing（**与吸附同一个查询、同一份进程内缓存**，
  //   所以不额外增加跨进程调用次数）。返回 0 = 查询失败/非法 ⇒ 调用方（RelayoutAndRedraw）
  //   把 LayoutInput.tileStep 留 0 ⇒ 引擎走旧契约回退。
  int TileStepPx() const;

  // ---- B4k：收起态标签（块下自定义名；空 = 不显示）----
  std::wstring label_ = L"文件夹";

  // ---- B4 切片 3 状态 ----
  // ---- B7a-2：背板（抓帧 → CPU 材质 → 玻璃）----
  CaptureService* capture_ = nullptr;
  uint64_t backdropToken_ = 0;
  std::mutex backdropMu_;
  // ---- D77b（2026-10-25）：桌面宿主快照的异步执行器（不占用 UI 线程）----
  std::unique_ptr<DesktopBackdropService> desktopSvc_;
  double lastShotRequestMs_ = -1.0e9;   // 上一次请求的时刻（节流用；anim_ 的单调时钟）
  double lastRefreshMs_ = -1.0e9;       // 上一次陈旧刷新（4s 节流）
  double createMs_ = -1.0;              // D77e：窗口创建时刻（预热延后判据）
  // D64（2026-10-22）：DComp 呈现层（内容层；玻璃层 S3 叠在它下面）
  std::unique_ptr<CompositionHost> comp_;

  // ---- G4（2026-10-23）：GPU 玻璃层（仅 --dcomp）----
  //   背板 = backdropCur_（PrepareBackdrop：模糊+未饱和，着色器自己做 saturate），
  //   按 seq 上传到共享设备纹理；玻璃几何 = 静止态（panel / icon）+ 插值半径。
  //   morph 期间不用 GPU 玻璃（内容层 CPU 玻璃接管，端点由 D68 连续性保证）。
  GpuGlass gpu_;
  ID3D11Texture2D* gpuBgTex_ = nullptr;          // 背板（R8G8B8A8 装 BGRA 字节）
  ID3D11ShaderResourceView* gpuBgSrv_ = nullptr;
  uint64_t gpuBgSeq_ = 0;                        // 已上传的背板序号
  int gpuBgW_ = 0, gpuBgH_ = 0;
  void RenderGpuGlassFrame();
  bool gpuDisabled_ = false;   // G4：SEH 捕获到渲染异常后停用玻璃层（内容层照常）   // G4：GPU 渲 + 回读（静态帧专用，v1；直渲待查 d3d11 AV）
  friend DWORD RenderGpuGlassFrameGuard(FolderWindow* self, void** faultAddr);

  // 2026-10-22：`desktopMounted_` 已随桌面层挂载一起移除（产品改为 owner(Progman) 落在图标之上）。
  std::shared_ptr<std::vector<uint8_t>> backdropCur_;
  std::shared_ptr<std::vector<uint8_t>> backdropSharpCur_;
  RECT backdropRect_{};
  // ---- A4 / KI-198（2026-10-28）：**缓冲区像素尺寸**，与 `backdropRect_`（屏幕矩形）解耦 ----
  int backdropW_ = 0;
  int backdropH_ = 0;
  int backdropSharpW_ = 0;
  int backdropSharpH_ = 0;
  uint64_t backdropSeq_ = 0;
  GlassParams backdropParams_{};
  double glassStrength_ = 0.5;   // settings.glassStrength（0–1）
  double glassOpacity_ = 0.68;   // G4：settings.glassOpacity（GPU 玻璃体不透明度）
  double veilStrength_ = 0.5;    // G4：settings.veilStrength（白纱权重系数）
  double backdropBlur_ = 0.6;    // settings.backdropBlur（0–1，D67）
  bool contentDark_ = true;      // B7b-1：settings.theme 解析后的内容色档（true = 深色档/白字）
  // ---- B7b-2：悬停/按压状态（-1 = 无）----
  int hoverIndex_ = -1;
  int pressIndex_ = -1;
  bool trackingLeave_ = false;   // 已投递 TrackMouseEvent(TME_LEAVE)
  // 2026-12-29：苹果原生微交互（悬停渐入 / 按压缩放弹簧回弹 / 随动边缘镜面高光；收敛即停表）
  float hoverAlpha_ = 0.0f;
  int pressAnimIndex_ = -1;
  float pressScale_ = 1.0f;
  float pressScaleVel_ = 0.0f;
  float lightShiftDeg_ = 0.0f;
  float lightShiftTarget_ = 0.0f;
  bool microAnimActive_ = false;
  double microAnimLastMs_ = 0.0;
  void EnsureMicroAnim();
  void StopMicroAnim();
  void StepMicroAnim();
  void UpdateHover(POINT clientPt);   // 由 WM_MOUSEMOVE / 探针调用（客户区坐标）
  void ClearHoverAndPress();          // 收起、开始拖动、失焦时清
  // ---- B7b-3b/3c（2026-10-28）：气泡的三个动作 ----
  //   `ArmNameTip(cell)`：悬停落在被截断的格子上 ⇒ 起一个 600ms 的一次性定时器
  //     （测量放在这里而不是定时器里：用户可能飞快扫过 9 个格子，量测会在每条上跑一次，
  //      而未截断的格子根本不该起定时器 —— "先判再等"比"先等再判"少一堆无用唤醒）。
  //   `FireNameTip()`：定时器到点 ⇒ 再确认"还是同一格、还展开、没在动"才弹。
  //   `CancelNameTip()`：清待弹状态并摘定时器（**不**隐藏已经弹出的气泡 —— 那由 HideBubbles 做）。
  void ArmNameTip(int cell);
  void FireNameTip();
  void CancelNameTip();
  void HideBubbles();
  // 操作反馈（3c）：显示一条短提示并自动隐藏。holdMs 决定停留时长。
  void ShowFeedback(const std::wstring& text, const RECT& anchorScreen, UINT holdMs);
  // 条目的显示名（与面板上画的那个字符串**同源**：model_ 优先，其次 B4 的 items_）
  std::wstring DisplayNameForIndex(int idx) const;
  // 格子矩形（屏幕坐标）；越界/未展开返回 false
  bool CellRectScreen(int cell, RECT* out) const;
  // B7b-3（F7）：2s 轮询生命周期
  std::set<std::wstring> runningExe_;   // 最近一次快照（小写 basename）
  bool processPolling_ = false;
  void StartProcessPolling();
  void StopProcessPolling();
  bool prewarmOnly_ = false;     // 启动预热：拿到首帧后背板即退订（不常驻抓帧）
  bool prewarmTried_ = false;
  RECT prewarmPanelRect_{};      // 预热时的面板几何；变了就允许再预热
  // ---- KI-229（2026-10-27）：拖动闪动的观测（见 backdropDropsForTest 的说明）----
  int backdropDrops_ = 0;        // backdropCur_ 被作废的次数（原因侧；正常拖动应恒为 0）
  int backdropMissFrames_ = 0;   // "上一帧有、这一帧没有"的次数（现象侧）
  bool hadBackdropLastFrame_ = false;
  int dragStatDrops0_ = 0;       // 本次拖动起点快照（松手时打印增量，便于人工复核）
  int dragStatMiss0_ = 0;
  // force=true：忽略"已覆盖"与节流（陈旧刷新用）
  void StartBackdropCapture(const RECT& travelScreen, bool oneShot = false, bool force = false);
  // D63（2026-10-22，用户裁定「取消背景识别」）：**产品不再调用**下面的旧实现。
  //   保留它只为一次可回滚的开关（把 StartBackdropCapture 里的 early-return 去掉即可恢复），
  //   下一批会把整条背板链（订阅/材质/BackdropInput）一并删除，届时此声明也删。
  void StartBackdropCaptureLegacy(const RECT& travelScreen, bool oneShot);
  void StopBackdropCapture();
  void MaybePrewarmBackdrop(bool openingSoon = false);
  void RefreshBackdropWhenIdle();   // D77：动画落定后补抓（只在静止时抓，不占动画预算）
  // D77b：把工作线程的结果搬进 backdropCur_。
  //   为什么渲染前也要调：消息路径（kBackdropMsg）只在真正跑消息循环时有；
  //   探针/夹具（`--dump-widget` 用 Sleep 等背板、不发消息）会永远取不到 ⇒ 出图是假的。
  bool TakeBackdropIfReady(bool* unchanged = nullptr);
  void RestartBackdropForGlass();   // 滑块去抖后重建（正展开时）

  Renderer renderer_;
  Animator anim_;             // 切片 4：展开/收起/翻页动画
  folder_detail::FrameTotals frameTotals_;

  folder_detail::SubmitSurface submission_;
  void ReleaseSubmitResources() { submission_.Release(hwnd_); }
  folder_detail::FrameTrace<FrameSample, kMaxFrameSamples> frameTrace_;
  // KI-290：动画期真正发生的"画布 resize"次数。正常 = **0** —— 画布在 Start 那一帧
  //   由 `RelayoutAndRedraw` 一次铺开，之后 `TickAnimation` 的幂等守卫不该再动手；
  //   非 0 说明有别的路径在改窗口（例如外部 relayout），是要查的信号。
  int animCanvasResizes_ = 0;
  // D54：自走帧循环的防重入标志。循环内会泵消息 ⇒ 可能再次派发 WM_TIMER、
  //   或派发"动画期间又点了一下图标"的消息（后者会让 Animator 改方向，**不**需要递归）。
  bool animFrameLoopActive_ = false;
  // 探针用：关掉 DwmFlush 做对照（产品默认 false = 照契约调用）
  bool dwmFlushDisabled_ = false;
#ifdef MF_WITH_PROBES
  // 探针用：强制 RenderToSurface 走"窗口生长"路径（见 SetGrowAnimForTest 注释）
  bool growAnimForTest_ = false;
  // 形变期内容缩放模型。默认值 = **产品默认**（KI-128 后为 Contain）；探针只把它当"三模型对照"的开关。
  RenderInput::MorphScale morphScaleForTest_ = RenderInput::MorphScale::Contain;
#else
  static constexpr bool growAnimForTest_ = false;
  static constexpr auto morphScaleForTest_ = RenderInput::MorphScale::Contain;
#endif
  // ⚠ KI-177（D56）：`morphSingleContentForTest_` 已删除（两趟复合路径与其对照段落一并删除）。
  int focusedCell_ = -1;
  int lastActivated_ = -1;
  // 引擎自己重排窗口时置位：避免 WM_WINDOWPOSCHANGED 把"引擎移动"误记成"用户放置"（锚点被带偏）
  bool selfMoving_ = false;

  // ---- 交互激活 / 鼠标捕获（2026-10-14 用户实测根因修复）----
  // 根因（日志铁证）：挂件是 WS_EX_NOACTIVATE，而 SetExpanded 只**摘掉样式**——
  //   **摘样式并不会让窗口变成激活态**。于是"展开后直接点别处"时我们从未激活过，
  //   WM_ACTIVATE(WA_INACTIVE) 根本不产生 ⇒ 不收起；WM_KEYDOWN 也永不送达 ⇒ 键盘失效。
  //   试用日志：10 次"面板外收起"**每次前面都有一次面板内点击**，而"失去键盘焦点"为 0 次。
  // 修法：展开时**真正激活**窗口（SetForegroundWindow + SetFocus）；
  //   若激活被系统拒绝（后台进程常见），退化为 SetCapture 兜底，保证"面板外点击"仍能收起。
  bool captureHeld_ = false;      // 我们当前是否持有鼠标捕获
  bool captureFallback_ = false;  // 是否因"激活失败"而改用捕获兜底
  bool selfReleasing_ = false;    // 区分"主动 ReleaseCapture"与"被外力夺走"
  bool contextMenuOpen_ = false;  // 自己的弹出菜单运行期间由系统管理鼠标捕获
  void PrepareForInteraction();   // 展开时：激活（失败则捕获兜底）
  void ReleaseInteraction();      // 收起时：解除兜底
  void SyncCapture();             // 按 (drag_.active || 兜底) 收敛捕获 —— 唯一实现

  folder_detail::PanelShape panelShape_;
  void RebuildPanelShape();

  folder_detail::DragState drag_;

  GridSpec grid_{3, 3};
  // （2026-10-15 D29：原 `ExpandDir expandDir_` 已删除 —— 面板改为以块中心对称放大，
  //   不再有展开方向。）
  std::vector<Item> items_;
  std::vector<RenderItem> renderItems_;   // 图标已解析（SetItems 时一次做完，帧内不解析）
  IconResolver iconResolver_;
  LayoutResult layout_{};
  // ---- 2026-10-15：**展开态包围盒缓存**（收起动画的唯一端点来源）----
  // 为什么必须缓存：收起时 `expanded_` 已是 false ⇒ `RelayoutAndRedraw()` 按"收起态"算布局，
  //   `layout_.widget` **已被覆写成收起包围盒** ⇒ 若拿它当插值终点则 `from == to`，
  //   收起动画**一帧跳完**（实测观感：窗口瞬间缩到最小、只有内容在淡变，很跳）。
  //   ⇒ 展开期间把 `layout_.widget` 记一份，收起时拿它当"起点"。
  RECT expandedWidgetRect_{};
  RECT resizeFromRect_{};
  RECT resizeToRect_{};
  bool expanded_ = false;
  bool fixedMode_ = false;
  int currentPage_ = 0;
  double pageStart_ = 0.0;  // 快速翻页时可以从两页之间继续
  double PagePosition(double progress) const;
  std::vector<RECT> hitTable_;   // 与 HitPart 对应：0=图标块，1=面板，其后=条目格
  long long frames_ = 0;

  // 持续记录的最后位置（窗口销毁后 GetWindowRect 会返回 0,0，不可信）
  POINT lastPos_{0, 0};
  bool hasLastPos_ = false;

  // ======================= B5（2026-10-17）：拖放 / 排序 / 菜单 / 撤销 =======================
 public:
  // B5 的条目比 B4 的 Item 多带"来源/是否 owned 副本"两个字段 —— 那决定"移除引用"要不要删文件。
  //   为了不破坏 B4 已有的 Item（探针大量在用），B5 用独立的 SetModel 入口。
  void SetModel(std::vector<b5::Item> items, const std::wstring& ownedRoot);
  const std::vector<b5::Item>& model() const { return model_; }
  const std::wstring& ownedRoot() const { return ownedRoot_; }

  // 启动钩子（B5）：键盘 1-9 / Enter 真正启动条目。返回 false = 启动失败（由调用方记日志）。
  //   为什么不直接调 LaunchService：FolderWindow 不认识 shell 层（依赖方向单向），
  //   而且探针要能在不真启动程序的前提下断言"按了 1 启动的是第几项"。
  using LaunchFn = std::function<bool(const b5::Item& item, bool admin)>;
  void SetLaunchHook(LaunchFn f) { launch_ = std::move(f); }
  // 最近一次"启动某条目"对应的**全局条目下标**（-1 = 无）。B5 起不再只是页内格号。
  int lastLaunchedItemIndex() const { return lastLaunchedGlobal_; }
  // 启动当前页第 n 项（键盘 1-9 / Enter 的**唯一实现**）
  bool LaunchCell(int cell, bool admin);

  // 每次按索引重新取配置，避免 folders 扩容后持有悬空指针。保存失败时移除操作要回滚。
  using FolderConfigFn = std::function<FolderConfig*()>;
  using PersistFn = std::function<bool()>;
  void SetPersistHook(FolderConfigFn folder, PersistFn save);

  // 右键菜单（F2）：条目 6 项，项与项序 = 设计-v6 §3 冻结清单。
  //   返回被点击的菜单项 id；-1 = 用户取消。**不在这里执行动作**（执行要 IO，交给 main/probe），
  //   这样"菜单长相与项序"可以被断言，而"执行结果"另用 --test-undo 覆盖。
  enum MenuItem : int {
    kMenuNone = -1,
    kMenuRename = 1,
    kMenuRemoveRef,
    kMenuOpenFolder,
    kMenuCopyPath,
    kMenuRunAsAdmin,
    kMenuProperties,
  };
  static const std::vector<std::wstring>& MenuLabels();   // 冻结清单（顺序即菜单顺序）
  // 弹出条目菜单并返回所选 id（阻塞直到用户选择）。cell<0 = 收起态图标右键。
  int ShowItemMenu(int cell);
  // 菜单项 id ↔ 冻结清单下标（v0.5 起：顺序即菜单顺序，**别处不得再写一份**）
  static int idForIndex(int index);
  // 夹具：不弹真实菜单，直接注入"用户点了哪一项"
#ifdef MF_WITH_PROBES
  void InjectMenuChoiceForTest(int id) { injectedMenuChoice_ = id; }
#endif
  // 剪贴板操作按调用传入。setData 成功后接管句柄，失败时仍由调用方释放。
  struct ClipboardOps {
    std::function<BOOL(HWND)> open;
    std::function<BOOL()> empty;
    std::function<HANDLE(UINT, HANDLE)> setData;
    std::function<BOOL()> close;
    std::function<HGLOBAL(UINT, SIZE_T)> allocate = GlobalAlloc;
  };
  // 对第 cell 个条目执行菜单动作（产品与夹具**同一条路径**）
  //   返回 false = 该动作本次未执行（例如条目已失效、或不是可执行文件）
  bool InvokeMenuItem(int cell, int id, uint64_t targetId = 0);
  bool InvokeMenuItem(int cell, int id, const ClipboardOps& clipboard, uint64_t targetId = 0);
  // 上一条撤销的提示文案（§7.9.1 要求"目标已不在"时必须明说；探针按它断言）
  const std::wstring& lastUndoMessage() const { return lastUndoMessage_; }

  // ---- B6：面板级右键菜单（设计-v6 §3 冻结 **7 项**）----
  //   与条目菜单分开：「展开/收起」「新建程序文件夹」「重命名」「排序方式」「打开数据文件夹」
  //   「设置」「退出」。其中只有**展开/收起与排序**是本窗口自己能做的，
  //   其余要落盘/开系统目录/开窗口 ⇒ 交给 main 的 panelMenu_ 钩子（依赖方向仍单向）。
  enum PanelMenuItem : int {
    kPanelMenuNone = -1,
    kPanelMenuToggle = 201,   // 展开/收起
    kPanelMenuNewFolder,      // 新建程序文件夹
    kPanelMenuRenameFolder,   // 重命名
    kPanelMenuSortByName,     // 排序方式 → 按名称
    kPanelMenuSortByAdded,    // 排序方式 → 按添加顺序
    kPanelMenuOpenData,       // 打开数据文件夹
    kPanelMenuSettings,       // 设置（B6b 的面板）
    kPanelMenuExit,           // 退出
    kPanelMenuToggleFixedMode = 209,  // 切换为固定模式 / 切换为缩放模式
  };
  static const std::vector<std::wstring>& PanelMenuLabels();   // 顶层 8 项，顺序即菜单顺序
  std::vector<std::wstring> PanelMenuLabelsForState() const;   // 按当前模式返回动态切换文案
  // B6b：右键菜单的分派规则（**可判定**，不再埋在 WndProc 的 if 链里）
  //   展开态：格 → 条目菜单；空白/外框内 → 面板菜单
  //   收起态：图标块 → **面板菜单**（UI-v8 §5：「与面板菜单同源」，保证"设置/新建/退出"可用）
  enum class MenuKind { None, Item, Panel };
  MenuKind MenuKindForPoint(POINT ptScreen, int* cell = nullptr) const;
  void SetPanelMenuHook(std::function<void(int)> f) { panelMenu_ = std::move(f); }
  // B7a-2：抓帧服务（由 main 注入；为空 = 只走保底材质）
  void SetCaptureService(CaptureService* c) { capture_ = c; MaybePrewarmBackdrop(); }
  int ShowPanelMenu();   // 弹出并返回所选 id（排序子项直接返回 kPanelMenuSortBy*）
  // 执行面板菜单动作。返回 false = 该 id 不被本窗口接受（由调用方决定是否报错）
  bool InvokePanelMenuItem(int id);
#ifdef MF_WITH_PROBES
  void InjectPanelMenuChoiceForTest(int id) { injectedPanelChoice_ = id; }
#endif
  // 排序（产品与夹具同一条路径）：按名称升序 / 按**进入本窗口时**的添加顺序
  bool SortModel(bool byName);
  // 最近一次面板菜单动作（供 main 分派；测试断言用）
  int lastPanelMenuAction() const { return lastPanelMenuAction_; }

  // 内部拖动排序（M3b）：mouse-capture + 落点动画，不走 OLE（设计-v6 §7.9）
  //   Begin/Cancel/Commit 三个入口让探针能驱动"按下→拖过 →松手"而不用注入真实输入。
  bool BeginInternalDrag(int cell, const POINT* startScreen = nullptr);
  void UpdateInternalDrag(POINT ptScreen);
  void CancelInternalDrag();
  // 提交：order 重排 + 落盘 + 记撤销。返回是否真的改变了顺序。
  bool CommitInternalDrag(POINT ptScreen);
  bool internalDragging() const { return idrag_.active; }
  int dropInsertionIndex() const { return dropIndex_; }   // <0 = 无插入位（供渲染/断言）

  // ---- B7b-4a（2026-10-28）：外投影边距（DIP）----
  //   0 = 关闭（"窗口矩形 = 内容包围盒"逐值成立）；>0 ⇒ 窗口四周各加这么多像素，
  //   那圈只承载投影。产品入口显式开 12 DIP（见 main.cpp）。
  int ShadowMarginPx() const;
  RECT InflateByShadow(RECT r) const;

  // ---- 2026-11-03（KI-290）：动画期的**固定画布**（屏幕坐标，未加 margin）----
  // 为什么（用户：「有没有可能是你代码太复杂了」——是，而且复杂在**每帧改窗口尺寸**这一条）：
  //   窗口逐帧改尺寸会连带 4 项每帧重做：
  //     ① `Renderer` 的 WIC 位图 + D2D RT（`cachedW/H` 变 ⇒ 新建 + 清零 ~0.9MB）
  //     ② 提交侧的 DIB section（`dibW/H` 变 ⇒ CreateDIBSection/DeleteObject）
  //     ③ `UpdateLayeredWindow` 的表面（尺寸变 ⇒ DWM 重新分配）
  //     ④ `SetWindowPos` 本身（DWM 重定位/重排）
  //   ⇒ 4.4ms 的工作时间里有一大块是**为了改尺寸而付的固定税**，单帧尖峰一撞就掉帧。
  //   做法：动画期窗口恒为"两端矩形的**并集** + margin"（内容整个行程都在里面），
  //     每帧只改 `viewportF`（内容几何，浮点）。窗口边是 **alpha=0 的透明区**
  //     （分层窗按 alpha 命中 ⇒ 不吃鼠标、不遮挡），所以画布大一圈**看不出来**。
  //   ⇒ 位图/RT/DIB/ULW 表面在整段动画里**尺寸不变**，四项税一次付清；动画结束那一帧
  //     再由 `justFinished` 收回终态矩形（一次收尾 resize）。
  //   返回空矩形 = 当前不是生长动画（翻页不动几何，也不该换画布）。
  RECT AnimCanvas() const;
  int shadowMarginDip() const { return shadowMarginDip_; }
  void SetShadowMarginDip(int dip);   // 改值会重排（窗口矩形随之变化）

  // ---- 2026-10-28（KI-231①）：生长动画期"点击排队"的**策略**（纯函数，供门禁断言）----
  //   为什么要有它：`HitTestPart` 在动画期只认 Panel（KI-194）⇒ 展开那 500ms 里点条目
  //   什么都不会发生，用户感知就是"点了没反应"（KI-231①）。
  //   策略：**展开**动画跑到 55% 之后、且点落在终态面板的某个格子上 ⇒ 记下来，
  //   等动画落定那一帧再执行（`TickAnimation` 的 justFinished 分支）。
  //   · 为什么要 55% 门槛：动画早期窗口还接近收起块、内容整体被放大 ⇒ 按终态几何解出的
  //     格子与用户**看到的**那个格子可能不是同一个；过晚又会几乎等于"动画结束才生效"。
  //     55% 与 `NameAlphaFor` 的起亮位置一致（名字开始可读时，格位也基本对齐）。
  //   · 为什么只认 Expand：收起动画里点格子没有"要启动"的语义（收起是整体动作）。
  static bool ShouldQueueClickDuringGrow(bool expanded, bool running, AnimKind kind,
                                         double progress);
  // 观测：排队点击**真正兑现**了几次（人工试用 / 门禁明细用；不作为硬判据 —— 它是时机的函数）
  int growClickFlushes() const { return growClickFlushCount_; }

  // ---- B7b-3b / 3c（2026-10-28）：气泡（名称 tooltip + 操作反馈）----
  //   同一个 `ui/BubbleWindow` 窗口承担两件事：悬停 600ms 显示**被截断的完整名称**（3b），
  //   以及启动失败/成功的即时反馈（3c）。分开建两个窗口没有好处（都要 topmost + 点击穿透）。
  //   ⚠ 探针里的窗口从不 `ShowWindow` ⇒ 气泡**不会真的弹**（`IsWindowVisible` 为假时只记决策）。
  //     可判定的部分是"该不该弹、弹什么"（下面三个访问器）；上屏观感属人工验收项。
  static bool ShouldShowNameTip(bool expanded, bool animating, bool truncated);
  // 悬停后多久才弹（ms）。600 与系统 tooltip 的默认初值同量级：
  //   太短会在"鼠标扫过格子"时频繁闪，太长会让用户以为没做这个功能。
  static constexpr UINT kNameTipDelayMs = 600;
  // 反馈停留时长（ms）：失败/缺失要读得完（2.4s），成功只要"看见过"（1.2s）。
  //   为什么成功也给一条：用户反馈过"点了没反应"，而"启动成功"与"点了没生效"在
  //   **启动慢的程序**上肉眼几乎分辨不出（双击后 1~3s 才有窗口出现）。
  static constexpr UINT kFeedbackHoldOkMs = 1200;
  static constexpr UINT kFeedbackHoldFailMs = 2400;
  // 气泡的两个**一次性**定时器 id（`SetTimer` 一次、到点自己 KillTimer；不进自走循环）。
  //   为什么放在头文件：`--test-widget` 需要向窗口投递**同一条** WM_TIMER 走真实分支 ——
  //   探针里的"悬停"是合成的（真实光标不在窗口上），等 600ms 真定时器会先被
  //   WM_MOUSELEAVE 把 hover 清掉（实测踩到），那样测到的是"离开后不该弹"。
  static constexpr UINT_PTR kNameTipTimerId = 0x4D4B;    // 'MK'
  static constexpr UINT_PTR kBubbleHideTimerId = 0x4D4C; // 'ML'
#ifdef MF_WITH_PROBES
  const std::wstring& tooltipTextForTest() const { return tooltipText_; }
  const std::wstring& feedbackTextForTest() const { return feedbackText_; }
  int tooltipCellForTest() const { return tipCell_; }   // -1 = 无待弹提示
  int tooltipFireCountForTest() const { return tipFireCount_; }   // 真的弹了几次（观测）
  BubbleWindow* bubbleForTest() { return bubble_.get(); }
#endif

  // 撤销（F6 / D17）：Ctrl+Z 或菜单。返回被撤销的那条记录的种类（用于日志/断言）
  bool Undo();
  size_t undoDepth() const;
  // 夹具：清空撤销栈（每个用例独立，避免上一条用例的记录混进来）
#ifdef MF_WITH_PROBES
  void undoStackClearForTest();
  std::wstring topRemoveBackupForTest() const;
  // 夹具：模拟"拖出后发生的破坏性变更"——**走产品同一条落盘+记撤销路径**。
  //   为什么不直接调 b5::PlanDragOutUndo 就完事：那样验的是纯函数，验不到"产品是否真的
  //   先查 destPath 再反做、是否把条目表写回、是否落盘"。这两个入口把这条链跑通。
  //   （真实的 DoDragDrop 不能无人值守地发起 —— 它会接管用户鼠标，违反"不打扰用户"的原则）
  void simulateDragOutMoveForTest(int cell, const std::wstring& destPath);
  void simulateDragOutCopyForTest(int cell, const std::wstring& destPath);
#endif

  // 拖去 / 拖出（S4）：对第 cell 个条目发起 OLE 拖出。effect **读回**目标实际采用的值。
  //   onFinished 在 DoDragDrop 返回后同步调用（参数为实际 effect 与目标路径，后者可能为空）。
  using DragOutFinishedFn = std::function<void(int cell, b5::DropEffect effect)>;
  void SetDragOutFinishedHook(DragOutFinishedFn f) { dragOutFinished_ = std::move(f); }
#ifdef MF_WITH_PROBES
  using DragOutRunnerForTestFn =
      std::function<b5::DropEffect(const std::vector<std::wstring>& paths, DWORD allowed,
                                   DWORD* rawOut)>;
  void SetDragOutRunnerForTest(DragOutRunnerForTestFn f) { dragOutRunnerForTest_ = std::move(f); }
#endif
  bool StartDragOut(int cell);

  // ---- 拖放宿主（供 OLE DropTarget 与 --test-drop 直接驱动）----
  b5::DropTargetInfo QueryDropTargetInfo(POINT ptScreen, bool rightHalf) const;
  // 拖入落点：返回 true = 已接受（此时面板上已经出现**占位条目**，A2 的 ≤300ms 从这里起算）
  bool AcceptDropFiles(const std::vector<std::wstring>& paths, int insertionIndex);
  void SetDropHighlight(int index);
  void OnDropHover(POINT ptScreen, const b5::DropTargetInfo& info, bool accepted);
  void OnDropLeave();
  bool AcceptInternalTransfer(const std::wstring& sourcePath, bool ownedCopy,
                              int insertionIndex, bool* crossVolumeFallbackCopy = nullptr);
  // 后台复制完成的通知取样（**只在 UI 线程调用**）：有完成项就定稿/回滚并落盘
  static constexpr UINT kDropReadyMessage = WM_APP + 13;
  void PumpDropCompletions();
  // 退出时停止接收拖入，等待现有任务并定稿，必须在最后一次保存前调用。
  void FinishDropCopies(ULONGLONG deadline = GetTickCount64() + 1500);
  size_t UnfinishedDrops() const;
#ifdef MF_WITH_PROBES
  void DropProgressForTest(std::function<void(const std::atomic_bool&)> hook);
  void BeforeDropPostForTest(std::function<void()> hook);
#endif
  int pendingDropCopies() const;
  // owned 根目录（默认 %APPDATA%\MacFolder\owned-<id>）
  static std::wstring DefaultOwnedRoot(const std::wstring& folderId);
  // 注册/撤销 OLE 拖放（Create 之后 / Destroy 之前）
  bool RegisterDropTarget(std::wstring* err);
  void UnregisterDropTarget();
  b5::DropTarget* dropTarget() { return dropTarget_; }

 private:

  std::vector<b5::Item> model_;
  std::wstring ownedRoot_;
  std::unique_ptr<b5::ItemStorage> storage_;
  std::unique_ptr<b5::UndoStack> undo_;
  b5::DropTarget* dropTarget_ = nullptr;
  std::unique_ptr<b5::DropHost> dropBridge_;   // 每个窗口自己的桥（不能是全局）
  // 拖入后台复制：每个 HWND 独立队列，FinishDropCopies 后不再接收新任务。
  std::unique_ptr<b5::DropCopyService> copies_;
  uint64_t nextItemId_ = 1;
#ifdef MF_WITH_PROBES
  int injectedMenuChoice_ = -2;   // -2 = 未注入（走真实菜单）
#endif
  int dropIndex_ = -1;            // 当前插入位（供日志与断言）
  // ---- B7b-4a（2026-10-28）：外投影的**窗口留边距**（DIP）----
  //   0 = 关闭（旧契约"窗口矩形 = 内容包围盒"逐值成立，既有夹具/断言全不受影响）。
  //   >0 时窗口四周各放大这么多物理像素，那圈像素只承载投影（见 RenderInput::shadowMarginPx）。
  //   ⚠ 代价（Windows 没有逐像素 alpha 穿透）：那圈 margin 会**吃掉鼠标** ——
  //     展开态点它 = 点外面（收起，语义正确）；收起态现在也算"点中块"（2026-10-31 起，
  //     见 HitTestPart：那圈不再是无反应的死区）。
  int shadowMarginDip_ = 0;

  // ---- 2026-10-31：拖动"只移动窗口、不重绘"的判据 ----
  //   记录**上一次真正出图时**的窗口尺寸与"面板相对窗口左上角"的偏移。
  //   三者都没变 ⇒ 位图内容相对窗口是同一幅 ⇒ 可以直接 SetWindowPos 平移（拖动跟手的关键）。
  //   ⚠ 有背板快照时**不能**跳过（玻璃要采样新位置的桌面），判据里显式排除。
#ifdef MF_WITH_PROBES
  int earlyResizeCount_ = 0;
  int surfaceResizeCount_ = 0;
#endif
  int drawnW_ = 0;
  int drawnH_ = 0;
  int drawnRelL_ = 0;
  int drawnRelT_ = 0;
  bool drawnValid_ = false;
  int dragSkipRedrawCount_ = 0;   // 拖动"只移不画"实际生效的帧数（探针读；见 dragSkipRedrawCountForTest）

  // ---- 2026-10-31：点击响应（反向切换 / 双击保护）----
  //   上一次"切换展开态"的时刻（GetTickCount64）。生长期再点一下块 = 反悔收起；
  //   但双击的第二击（<350ms）必须被吞掉，否则"双击图标"会变成"展开又收起"。
  unsigned long long lastToggleTick_ = 0;
  // ---- B7b-3b/3c（2026-10-28）：气泡状态 ----
  //   `tipCell_`：**待弹**的名称提示对应哪个格子（-1 = 无）。写入后由 `kTipTimerId` 兑现；
  //   任何"换格 / 离开 / 收起 / 翻页 / 开始拖动"都必须清掉它（否则会在别的地方弹出来）。
  std::unique_ptr<BubbleWindow> bubble_;
  int tipCell_ = -1;
  int tipFireCount_ = 0;
  bool toastActive_ = false;
  std::wstring tooltipText_;    // 最近一次"决定要弹"的名称（探针读；不代表窗口真的可见）
  std::wstring feedbackText_;   // 最近一次反馈文案（探针读；覆盖式）
  // ---- 2026-10-28（KI-231①）：生长动画期排队的点击（-1 = 无）----
  //   只在 `ShouldQueueClickDuringGrow()` 为真时写入；由 `TickAnimation` 的 justFinished
  //   分支兑现一次。任何"收起 / 新的一次按下"都会清掉它（避免隔一次动画偷偷启动）。
  int pendingLaunchCell_ = -1;
  int pendingLaunchPage_ = -1;
  uint64_t pendingLaunchItemId_ = 0;
  bool pendingLaunchHasItemId_ = false;
  bool pendingLaunchAdmin_ = false;
  bool pendingLaunchReleased_ = false;
  int growClickFlushCount_ = 0;   // 排队点击兑现次数（观测）
  int menuCell_ = -1;
  DragOutFinishedFn dragOutFinished_;
#ifdef MF_WITH_PROBES
  DragOutRunnerForTestFn dragOutRunnerForTest_;
#endif
  LaunchFn launch_;
  int lastLaunchedGlobal_ = -1;

  // B6：面板菜单（钩子 + 夹具注入 + 添加顺序快照）
  std::function<void(int)> panelMenu_;
  std::function<void()> positionCommitted_;
#ifdef MF_WITH_PROBES
  int injectedPanelChoice_ = -2;   // -2 = 未注入（走真实菜单）
#endif
  int lastPanelMenuAction_ = kPanelMenuNone;

  folder_detail::InternalDrag idrag_;
  bool dropHoverExpandArmed_ = false;
  bool autoExpandedByDrop_ = false;
  int dragEdgePageDir_ = 0;

  // 由界面产生的写动作统一走这几条（**每条都落盘 + 记撤销**，不各写一份）
  void CancelDragTimers();
  void UpdateDragEdgePaging(POINT ptScreen, bool active);
  void FireDropHoverExpand();
  void FireDragEdgePage();
  bool IsPointInCellContent(int cell, POINT ptScreen) const;
  bool BeginPanelDrag(POINT ptScreen, bool middleButton = false);
  void FinishPanelDrag();
  void ClearPendingLaunch();
  bool FlushPendingLaunch();
  bool StartDragOutByIndex(int idx, int reportCell);
  bool HandoffInternalDragToDragOut(POINT ptScreen);
  void RebuildRenderItemsFromModel();
  bool ApplyModelAndPersist(const std::wstring& why, std::vector<b5::Item>* previous = nullptr);
  int FindItemId(uint64_t id) const;
  // 选中格 → 条目下标（当前页内）；越界返回 -1
  int CellToItemIndex(int cell) const;
  // 屏幕点 → 插入位（面板内）；不在面板内返回 -1
  int InsertionIndexForPoint(POINT ptScreen) const;
  // 重命名 / 移除引用的真正实现（菜单动作与夹具共用）
  std::wstring RenameTarget(int idx) const;
  bool ApplyRename(int idx, const std::wstring& newName);
  bool ApplyRemoveReference(int idx);
  std::wstring lastUndoMessage_;
  std::unique_ptr<b5::UndoBackups> backups_;
  // 拖出 MOVE 后已被移出模型但可能尚未被资源管理器删掉的旧托管文件路径（下次拖入/退出时安全回收，防止 1-/2- 标号累积）
  std::vector<std::wstring> evictedOwnedPaths_;
  void ReclaimEvictedOwnedFiles(const std::vector<std::wstring>& incomingPaths = {});
};

}  // namespace mf
