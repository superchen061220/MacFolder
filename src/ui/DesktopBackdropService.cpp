// MacFolder · ui/DesktopBackdropService.cpp
// 见头文件开头的 D77b 说明：把 40–55ms 的宿主快照搬离 UI 线程。

#include "ui/DesktopBackdropService.h"

#include <windows.h>

#include <chrono>

#include "common/Log.h"

namespace mf {
namespace {

// ---- A4 / KI-198（2026-10-28）：全屏原图**进程内只留一份** ----
//   为什么：`FolderWindow` 每个窗口一个 service，而原图与"哪个窗口"无关（都是同一块桌面）。
//   实测 3 文件夹 × 30 项：收起 42.3MB / 展开 **51.3MB** —— 差的那 9MB 就是第二个窗口
//   又抓了一张全屏原图（`PrintWindow` 一次 = 一张 1920×1200 的 BGRA）。
//   现在谁先抓谁发布，其它窗口直接命中；TTL 与"覆盖不到请求区"的判定仍按各自 want 算。
//   ⚠ 只共享**原图**（未裁剪的宿主快照）；裁剪/模糊结果仍各窗口一份（尺寸不同、不能共享）。
struct SharedFull {
  std::mutex mu;
  std::shared_ptr<const DesktopBackdropResult> data;
  double ms = -1.0e9;   // 抓取时刻（NowMs）
};
SharedFull g_sharedFull;

}  // namespace

namespace {
// 全屏原图的保鲜期：壁纸/图标变了最多 4s 自愈；再密就是白烧 DWM。
constexpr double kFullTtlMs = 4000.0;

double NowMs() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace

DesktopBackdropService::~DesktopBackdropService() { Stop(); }

bool DesktopBackdropService::Start(HWND notify, UINT msg, std::wstring* err) {
  if (th_.joinable()) return true;   // 已启动
  if (!notify) {
    if (err) *err = L"notify 窗口为空";
    return false;
  }
  notify_ = notify;
  msg_ = msg;
  {
    std::lock_guard<std::mutex> lk(mu_);
    quit_ = false;
  }
  try {
    th_ = std::thread(&DesktopBackdropService::Loop, this);
  } catch (...) {
    if (err) *err = L"线程创建失败";
    return false;
  }
  return true;
}

void DesktopBackdropService::Stop() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (!th_.joinable()) return;
    quit_ = true;
  }
  cv_.notify_all();
  th_.join();
  std::lock_guard<std::mutex> lk(mu_);
  hasJob_ = false;
  hasResult_ = false;
  pending_ = false;
}

void DesktopBackdropService::Request(const RECT& rect, float sigmaDip, float saturate, int dpi) {
  {
    std::lock_guard<std::mutex> lk(mu_);
    want_ = rect;
    sigma_ = sigmaDip;
    sat_ = saturate;
    dpi_ = dpi;
    ++gen_;              // 旧请求（含正在跑的）结果一律作废
    hasJob_ = true;
    pending_ = true;
  }
  cv_.notify_one();
}

bool DesktopBackdropService::Take(DesktopBackdropResult* out) {
  if (!out) return false;
  std::lock_guard<std::mutex> lk(mu_);
  if (!hasResult_) return false;
  *out = std::move(result_);
  result_ = DesktopBackdropResult{};
  hasResult_ = false;
  return true;
}

void DesktopBackdropService::Loop() {
  for (;;) {
    RECT want{};
    float sigma = 0.0f, sat = 1.0f;
    int dpi = 96;
    uint64_t myGen = 0;
    {
      std::unique_lock<std::mutex> lk(mu_);
      cv_.wait(lk, [this] { return quit_ || hasJob_; });
      if (quit_) return;
      want = want_;
      sigma = sigma_;
      sat = sat_;
      dpi = dpi_;
      myGen = gen_;
      hasJob_ = false;
    }

    const auto t0 = std::chrono::steady_clock::now();
    DesktopBackdropResult r;
    std::wstring err;

    // ---- 缓存判定：只有"首次 / 4s 过期 / 覆盖不到请求区"才真抓全屏 ----
    //   2026-10-28（P0-3）：锁内**只做判定**，并拷一份原图指针（O(1)）。
    //   裁剪+模糊（3–8ms）必须放到锁外 —— 之前两者都在 `mu_` 里，
    //   UI 线程的 `Request()`（拖动时每次 WM_MOUSEMOVE）与 `Take()`（每帧）被整段阻塞。
    bool needCapture = false;
    std::shared_ptr<const DesktopBackdropResult> src;
    {
      std::lock_guard<std::mutex> gs(g_sharedFull.mu);
      const double now = NowMs();
      src = g_sharedFull.data;
      const bool haveFull = src && !src->bgra.empty();
      if (!haveFull) {
        needCapture = true;                 // 首次：无论如何都得抓一次
      } else if (expanded_.load(std::memory_order_acquire)) {
        needCapture = false;                // 展开态：只用旧原图重裁，绝不刷新
      } else if ((now - g_sharedFull.ms) > kFullTtlMs) {
        needCapture = true;
      } else {
        // 覆盖判定：先按宿主矩形**夹一遍**再比。
        //   请求区常带负偏移（面板贴边时 `travel - margin` 会到屏幕外），
        //   拿原始 want 比会永远"没覆盖" ⇒ 每次请求都重抓全屏
        //   （实测：命中恒 0、2 次展开 = 2 次 PrintWindow）。
        RECT w = want;
        w.left = (std::max)(w.left, src->screenRect.left);
        w.top = (std::max)(w.top, src->screenRect.top);
        w.right = (std::min)(w.right, src->screenRect.right);
        w.bottom = (std::min)(w.bottom, src->screenRect.bottom);
        const bool usable = (w.right - w.left >= 8) && (w.bottom - w.top >= 8);
        // 夹完仍与缓存区不同 ⇒ 说明请求跑到了宿主覆盖不到的地方（换屏）才重抓
        RECT inter{};
        IntersectRect(&inter, &w, &src->screenRect);
        needCapture = !usable || !EqualRect(&inter, &w);
      }
      if (!needCapture) fullHits_.fetch_add(1, std::memory_order_relaxed);
    }   // 锁内只拷指针（不是拷贝几 MB 像素）

    // 交互闸：动画期间不许真抓（见 SetAnimating 的说明）
    if (needCapture && animating_.load(std::memory_order_acquire)) {
      const bool haveCache = (src != nullptr && !src->bgra.empty());
      if (!haveCache) {
        std::lock_guard<std::mutex> lk(mu_);
        pending_ = false;                     // 放弃本次：下次静止时再补
        dropped_.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      needCapture = false;                    // 有缓存 ⇒ 退回只裁剪（快，不碰 DWM）
    }

    // 真抓前**等动画结束**：`PrintWindow(Progman)` 会逼 DWM 重画全屏，
    //   与展开/收起动画并行时实测把 500ms 动画打成 803ms / 14 帧。
    //   等不到（超过 1.5s）就放弃本次，交给下一次请求。
    if (needCapture && animating_.load(std::memory_order_acquire)) {
      int waited = 0;
      while (animating_.load(std::memory_order_acquire) && waited < 1500) {
        Sleep(5);
        waited += 5;
      }
      if (animating_.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(mu_);
        pending_ = false;
        dropped_.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
    }

    // ---- 缩放/模糊一律在锁外 ----
    bool ok = false;
    if (needCapture) {
      DesktopBackdropResult fullNew;
      if (CaptureDesktopHost(&fullNew, &err)) {
        // 先发布（锁内只做指针交换），再在锁外用这份**不可变**快照裁剪
        auto published = std::make_shared<const DesktopBackdropResult>(std::move(fullNew));
        {
          std::lock_guard<std::mutex> gs(g_sharedFull.mu);
          g_sharedFull.data = published;
          g_sharedFull.ms = NowMs();
        }
        fullCaptures_.fetch_add(1, std::memory_order_relaxed);
        src = published;
        ok = CropBlurBackdrop(*src, want, sigma, sat, dpi, &r, &err);
      }
    } else if (src) {
      ok = CropBlurBackdrop(*src, want, sigma, sat, dpi, &r, &err);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    bool deliver = false;
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (quit_) return;
      lastMs_.store(ms, std::memory_order_relaxed);
      if (myGen != gen_) {
        dropped_.fetch_add(1, std::memory_order_relaxed);   // 期间又来了新请求
      } else {
        pending_ = false;
        if (ok) {
          result_ = std::move(r);
          hasResult_ = true;
          completed_.fetch_add(1, std::memory_order_relaxed);
          deliver = true;
        } else {
          Log::Warn(L"D77b: 宿主快照失败 " + err);
        }
      }
    }
    // 动画期间**不投消息**：多出来的那一条 kBackdropMsg 会让"动画是否结束"的判定
    //   被插队（探针的 pumpUntilIdle 会提前返回 ⇒ 下一轮展开走反向接续 ⇒ 16ms 收尾），
    //   实测 `--test-widget` 因此间歇红 3 条。结果不丢：渲染路径每帧都会 Take。
    if (deliver && notify_ && !animating_.load(std::memory_order_acquire)) {
      PostMessageW(notify_, msg_, 0, 0);
    }
  }
}

}  // namespace mf
