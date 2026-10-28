#pragma once
// MacFolder · capture/CaptureService.h
// B7a-1（2026-10-21）：DXGI 桌面复制的**常驻服务**（批次卡 批次计划-v8 §B.4 B7a-1）。
//
// 为什么要单独一个模块（而不是塞进 Renderer）：
//   · 抓帧是"等待式 I/O + GPU 资源"，与渲染的"每帧画完"节奏不同；
//   · `DXGI_ERROR_ACCESS_LOST` 的重建、全屏/Win+D 的暂停，都属于**服务生命周期**，
//     混进渲染器会让两套资源生命周期互相污染。
//
// 隐私边界（设计-v6 §11 第 1 条，**硬约束**）：
//   · 只按订阅者的屏幕矩形 + bezelWidth 余量做区域拷贝；**不抓整屏、不落盘、不外发**；
//   · `AcquireNextFrame` 后**立即** `ReleaseFrame`（拷贝在同一帧内完成）；
//   · 抓帧频率上限默认 **30fps**，静止时（桌面无变化）**零来帧**；无订阅者/暂停时释放 duplication。
//
// ⚠ **D74（2026-10-25，用户明确要求）**：产品必须在任何截图/录屏下可见，因此
//   **产品窗口一律不设 `WDA_EXCLUDEFROMCAPTURE`，也不再订阅本服务做背板**。
//   本服务保留给探针/未来；探针里仍可用 WDA 做 A/B，但那是测试自己的标记窗，不是产品窗。
//   （旧约束：设了 WDA 之后挂件自己移动不会产生新帧 —— 这段历史见 B7a-1/B7a-2 计划。）

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mf {

struct CaptureFrame {
  uint64_t seq = 0;
  RECT regionPx{};              // 本帧覆盖的屏幕矩形（= 订阅并集，已按桌面裁剪）
  int w = 0;                    // regionPx 的宽高（像素）
  int h = 0;
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;   // 源帧格式（HDR / SDR 逐帧可能不同）
  const unsigned char* bgra = nullptr;        // **BGRA8**，仅在回调期间有效
  int stride = 0;                             // 字节
  double acquireMs = 0;         // 取帧（不含等待）
  double copyMs = 0;            // CopySubresourceRegion
  double mapMs = 0;             // Map + 转换 + Unmap
};

struct CaptureSpan {
  RECT dstPx{};                 // 合成缓冲内的目标矩形（相对订阅并集左上角）
  RECT srcPx{};                 // 该 output 上的源矩形（output 局部坐标）
  int outputIndex = 0;
};

struct CaptureOutputInfo {
  int index = 0;
  RECT boundsPx{};              // 桌面坐标
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

// 纯函数：把一个屏幕矩形按各 output 求交拆成若干 span。
//   为什么要单列：本机只有一块屏，真实跨屏测不了（B1 已登记）；但"不错位"可以
//   用合成布局矩阵在纯函数层判定（负坐标 / 部分重叠 / 完全在副屏）。
std::vector<CaptureSpan> SplitRegionAcrossOutputs(const RECT& regionPx,
                                                  const std::vector<CaptureOutputInfo>& outputs);

// 帧格式 → BGRA8 的逐像素读取（HDR = R16G16B16A16_FLOAT，SDR = B8G8R8A8_UNORM）。
// 暴露给探针做"抓到的像素是什么颜色"的判定。
struct CaptureRgb { unsigned char r = 0, g = 0, b = 0; };
CaptureRgb CaptureReadPixel(const unsigned char* base, int rowPitch, int x, int y, bool hdr);

class CaptureService {
 public:
  struct Options {
    int maxFps = 30;              // 隐私红线（设计-v6 §11）
    int bezelMarginDip = 28;      // 玻璃包围盒余量（UI 规格 bMax=28 DIP）
    bool autoSuspend = true;      // 全屏 / Win+D 自动暂停
  };

  struct Stats {
    uint64_t framesDelivered = 0;
    uint64_t framesAcquired = 0;
    uint64_t framesSkippedNoIntersect = 0;
    uint64_t timeouts = 0;
    uint64_t accessLostRebuilds = 0;
    uint64_t suspendTransitions = 0;
    double avgAcquireMs = 0;
    double avgCopyMs = 0;
    double avgMapMs = 0;
    double maxFrameMs = 0;
    int outputs = 0;
    bool suspended = false;
    bool running = false;
  };

  using FrameCallback = std::function<void(const CaptureFrame&)>;

  CaptureService();
  ~CaptureService();
  CaptureService(const CaptureService&) = delete;
  CaptureService& operator=(const CaptureService&) = delete;

  // 只建线程与状态，**不建 duplication**（隐私：没人订阅就不抓）。
  bool Start(const Options& opt, std::wstring* err);
  void Stop();
  bool running() const { return running_.load(); }

  // regionPx = 屏幕物理像素（调用方已含 bezel 余量）。
  // ⚠ 按"整个动画行程"订阅（见文件头）；返回 0 表示失败。
  uint64_t Subscribe(const RECT& regionPx, FrameCallback cb, std::wstring* err);
  // 2026-10-28（P1-5）：退订**保证在途回调已返回**才退出。
  //   原先只是从 subs_ 里摘掉就返回，而 `EmitFrame` 是在锁外调那批**已拷贝**的回调
  //   —— 于是"退订后销毁宿主"仍可能被正在跑的 `cb` 摸到，是典型的 UAF 窗口
  //   （宿主是 FolderWindow，回调里会写它的背板字段并 PostMessage）。
  //   ⚠ 因此**不得**在某个回调内部调用本函数（会自等待）。
  void Unsubscribe(uint64_t token);
  void UpdateRegion(uint64_t token, const RECT& regionPx);

  // D70：挪完订阅矩形后**主动逼一帧**。挂件被 WDA 排除 ⇒ 它自己移动不产生桌面变化，
  //   桌面静止时 duplication 不送帧 ⇒ 只 UpdateRegion 永远拿不到新区域的像素。
  //   （PumpDesktopOnce 是 private 的实现细节；这是给"拖动跟随"用的公开入口。）
  void RequestPump(const RECT& avoid) { PumpDesktopOnce(avoid); }

  // 手动暂停（自动暂停之外还有测试/产品需要）；暂停时释放 duplication。
  void Suspend();
  void Resume();
  bool suspended() const { return suspended_.load(); }

  Stats stats() const;

  // ---- 测试钩子 ----
  // 强制丢弃 duplication，让工作线程走"重建"路径（真实 ACCESS_LOST 无法无副作用制造：
  // 切分辨率/锁屏会影响用户桌面）。返回放开前的重建计数。
  uint64_t ForceAccessLostForTest();

  // ---- S1：成本拆分（决策闸门，见 docs/B7a1-计划-抓帧常驻化-20261021.md §2）----
  //   取**一帧**，在同一帧内重复 N 次"复用 staging 的拷贝 + 回读"，把三段分开计时。
  //   为什么不能按帧计时：AcquireNextFrame 等的是"桌面变化"（约一个刷新周期），
  //   会把 vsync 等待混进"拷贝成本"里 —— B1 的 17.1ms 就是这么来的。
  //   `makeChange`：在拿到 duplication 之后、取帧之前调用一次（制造一次桌面变化）。
  //   为什么要它：新建的 duplication 看不到"建之前"的帧；探针必须能"先建、再改、再取"。
  struct BenchResult {
    int iterations = 0;
    bool hdr = false;
    int w = 0, h = 0;
    double acquireMs = 0;
    double copyP50 = 0, copyP95 = 0, copyMax = 0;
    double mapP50 = 0, mapP95 = 0, mapMax = 0;
    double copyMapP50 = 0, copyMapP95 = 0, copyMapMax = 0;
  };
  bool BenchRegion(const RECT& regionPx, int iterations,
                   const std::function<void()>& makeChange, BenchResult* out, std::wstring* err);

 private:
  struct OutputState;
  struct Subscription {
    uint64_t id = 0;
    RECT regionPx{};
    FrameCallback cb;
  };

  bool EnsureOutputs(std::wstring* err);       // 建 device/duplication（首次或重建后）
  void ReleaseOutputs();
  bool RebuildOutput(size_t index);
  RECT UnionRegion() const;                    // 订阅并集（屏幕坐标，已裁剪到桌面）
  void WorkerLoop();
  // 桌面静止时 duplication 不送帧 ⇒ 新订阅时在**远离订阅区**的角落显示一个 4×4 小窗再销毁，
  //   逼出一帧（"帧泵"）。只在订阅从 0→1 时做一次；窗口是我们的、不出订阅区、不注入输入。
  void PumpDesktopOnce(const RECT& avoid);
  bool ShouldAutoSuspend() const;
  bool CopyOneOutput(OutputState& os, const RECT& unionPx, const std::vector<CaptureSpan>& spans,
                     std::vector<unsigned char>* composite, CaptureFrame* frame, UINT timeoutMs);
  ID3D11Texture2D* GetStaging(OutputState& os, int w, int h, DXGI_FORMAT fmt);
  void EmitFrame(const CaptureFrame& f);

  Options opt_{};
  std::atomic<bool> running_{false};
  std::atomic<bool> quit_{false};
  std::atomic<bool> suspended_{false};
  std::atomic<bool> wantRebuild_{false};
  std::atomic<bool> needPump_{false};
  std::atomic<bool> autoSuspendNow_{false};

  mutable std::mutex mu_;                      // 保护 subs_ / 统计
  std::vector<Subscription> subs_;
  uint64_t nextToken_ = 1;
  // 2026-10-28（P1-5）：在途回调计数（P1-5 的"退订等待"用它）。
  //   `EmitFrame` 在**同一个 mu_ 临界区**里既拷贝回调表又把计数 +1 ⇒ 退订方要么在
  //   拷贝之前把它摘掉（不会被调），要么看到计数非 0 而等待 —— 两条路不会漏。
  //   ⚠ 回调执行期间**不持 mu_**（否则回调里再调服务就自锁）。
  int cbInFlight_ = 0;
  std::condition_variable cbCv_;

  std::thread worker_;
  std::condition_variable wake_;
  std::mutex wakeMu_;

  std::unique_ptr<OutputState[]> outputs_;
  std::atomic<int> outputCount_{0};   // 由抓帧线程写、stats() 从任意线程读

  // 统计
  mutable std::mutex statsMu_;
  Stats stats_{};
  uint64_t forcedRebuilds_ = 0;
  bool suspendedByAuto_ = false;
};

}  // namespace mf
