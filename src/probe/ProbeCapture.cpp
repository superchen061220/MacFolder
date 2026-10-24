#include "probe/Probes.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include "capture/CaptureService.h"
#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "probe/DxgiCapture.h"

namespace mf {
namespace {

int g_checks = 0;
int g_bad = 0;
std::wstring g_table;

bool WriteReport(const std::wstring& dir, const std::wstring& name, const std::wstring& text) {
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring path = dir + L"\\" + name;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  // UTF-8 无 BOM（与既有判定表一致）
  const int need = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0,
                                       nullptr, nullptr);
  std::string utf8((size_t)need, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), utf8.data(), need, nullptr,
                      nullptr);
  DWORD written = 0;
  const BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
  CloseHandle(h);
  return ok != FALSE && written == utf8.size();
}

void Note(const std::wstring& text) {
  g_table += L"SKIP ";
  g_table += text;
  g_table += L"\n";
  Log::Info(L"[b7a1] SKIP " + text);
}

void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
  ++g_checks;
  if (!cond) ++g_bad;
  g_table += (cond ? L"OK   " : L"FAIL ");
  g_table += name;
  if (!detail.empty()) {
    g_table += L"  ";
    g_table += detail;
  }
  g_table += L"\n";
  Log::Info((cond ? L"[b7a1] OK   " : L"[b7a1] FAIL ") + name + L" " + detail);
}

std::wstring Fmt(double v, int digits = 2) {
  wchar_t buf[64]{};
  _snwprintf_s(buf, _TRUNCATE, (L"%." + std::to_wstring(digits) + L"f").c_str(), v);
  return buf;
}

const wchar_t* kMarkerClass = L"MFB7a1Marker";
COLORREF g_markerColor = RGB(255, 0, 255);   // 默认品红（每个窗口用属性覆盖）
std::atomic<bool> g_classReady{false};

LRESULT CALLBACK MarkerProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  const ULONG_PTR cv = (ULONG_PTR)GetPropW(h, L"mfcolor");
  const COLORREF color = cv ? (COLORREF)cv : g_markerColor;
  switch (m) {
    case WM_ERASEBKGND: {
      RECT r{};
      GetClientRect(h, &r);
      HBRUSH b = CreateSolidBrush(color);
      FillRect((HDC)w, &r, b);
      DeleteObject(b);
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(h, &ps);
      RECT r{};
      GetClientRect(h, &r);
      HBRUSH b = CreateSolidBrush(color);
      FillRect(dc, &r, b);
      DeleteObject(b);
      EndPaint(h, &ps);
      return 0;
    }
    default:
      return DefWindowProcW(h, m, w, l);
  }
}

HWND CreateMarker(int x, int y, int size, COLORREF color) {
  if (!g_classReady.load()) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = MarkerProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kMarkerClass;
    RegisterClassExW(&wc);
    g_classReady.store(true);
  }
  HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, kMarkerClass, L"MF-B7A1",
                           WS_POPUP | WS_VISIBLE, x, y, size, size, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  if (h) {
    SetPropW(h, L"mfcolor", (HANDLE)(ULONG_PTR)color);
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
  }
  return h;
}

// 与真实挂件同构的分层窗（WS_EX_LAYERED + UpdateLayeredWindow）。
//   为什么要单独测：B1 的 WDA 自反馈用的是普通窗；产品挂件全是分层窗，
//   "WDA 能不能排除分层窗"必须实测，不能从普通窗的结果推断。
HWND CreateLayeredMarker(int x, int y, int size) {
  HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, kMarkerClass, L"MF-B7A1L",
                           WS_POPUP | WS_VISIBLE, x, y, size, size, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  if (!h) return nullptr;
  HDC screen = GetDC(nullptr);
  HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = size;
  bi.bmiHeader.biHeight = -size;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  HGDIOBJ old = SelectObject(mem, bmp);
  unsigned char* p = (unsigned char*)bits;
  for (int i = 0; i < size * size; ++i) {
    p[i * 4 + 0] = 255;   // B
    p[i * 4 + 1] = 0;     // G
    p[i * 4 + 2] = 255;   // R
    p[i * 4 + 3] = 255;   // A（品红，预乘）
  }
  POINT pt{x, y};
  SIZE sz{size, size};
  POINT src{0, 0};
  BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  UpdateLayeredWindow(h, screen, &pt, &sz, mem, &src, 0, &bf, ULW_ALPHA);
  SelectObject(mem, old);
  DeleteObject(bmp);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  return h;
}

// 在给定帧里数"品红"像素（用于自反馈 A/B）与采样单点颜色。
int CountMagenta(const CaptureFrame& f, const RECT& regionPx) {
  if (!f.bgra) return -1;
  int n = 0;
  for (int y = 0; y < f.h; ++y) {
    for (int x = 0; x < f.w; ++x) {
      const int sx = f.regionPx.left + x, sy = f.regionPx.top + y;
      if (sx < regionPx.left || sx >= regionPx.right || sy < regionPx.top || sy >= regionPx.bottom)
        continue;
      // frame.bgra 已是 BGRA8（服务内部转换过），这里直接读字节
      const unsigned char* p = f.bgra + (size_t)y * f.stride + (size_t)x * 4;
      if (p[2] >= 240 && p[0] >= 240 && p[1] <= 24) ++n;
    }
  }
  return n;
}

bool SamplePixel(const CaptureFrame& f, int sx, int sy, unsigned char* r, unsigned char* g,
                 unsigned char* b) {
  if (!f.bgra) return false;
  const int x = sx - f.regionPx.left, y = sy - f.regionPx.top;
  if (x < 0 || y < 0 || x >= f.w || y >= f.h) return false;
  const unsigned char* p = f.bgra + (size_t)y * f.stride + (size_t)x * 4;
  *b = p[0];
  *g = p[1];
  *r = p[2];
  return true;
}

struct FrameSink {
  std::mutex mu;
  CaptureFrame last;                 // 仅用于回调期间拷贝的元数据（bgra 不保留）
  std::vector<unsigned char> pixels; // 最近一帧的拷贝（可选，测试用）
  std::atomic<uint64_t> count{0};
  std::atomic<bool> keepPixels{false};

  void OnFrame(const CaptureFrame& f) {
    std::lock_guard<std::mutex> lk(mu);
    last = f;
    last.bgra = nullptr;
    if (keepPixels.load() && f.bgra && f.w > 0 && f.h > 0) {
      pixels.assign(f.bgra, f.bgra + (size_t)f.stride * f.h);
    }
    count.fetch_add(1);
  }
};

double ProcessCpuMs() {
  FILETIME c{}, e{}, k{}, u{};
  if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return -1.0;
  ULARGE_INTEGER kk{}, uu{};
  kk.LowPart = k.dwLowDateTime;
  kk.HighPart = k.dwHighDateTime;
  uu.LowPart = u.dwLowDateTime;
  uu.HighPart = u.dwHighDateTime;
  return (double)(kk.QuadPart + uu.QuadPart) / 10000.0;
}

// 等待"count 增加"（最多 timeoutMs）
bool WaitFrames(FrameSink& sink, uint64_t before, int timeoutMs) {
  const double dl = NowMs() + timeoutMs;
  while (NowMs() < dl) {
    if (sink.count.load() > before) return true;
    Sleep(10);
  }
  return sink.count.load() > before;
}

}  // namespace

int RunTestCapture(const std::wstring& outDir, bool injectBreak) {
  g_checks = 0;
  g_bad = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"capture-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-capture 开始，输出目录: " + dir + (injectBreak ? L"（破坏模式）" : L""));
  g_table += L"# B7a-1 test-capture 判定表（服务常驻 / 自反馈 / ACCESS_LOST / 跨屏 / 预算）\n";
  if (injectBreak) g_table += L"> 破坏模式：把成本阈值改成不可能满足的 0ms\n";

  // ---- 纯函数：HDR(scRGB 线性) → sRGB 8bit ----
  //   为什么要单列：原实现是 `v*255`，漏了 linear→sRGB 传递函数 ⇒ **暗部整体塌黑**
  //   （用户 2026-10-22 上报「玻璃在暗处变黑」）。函数从 B7a-1 起就存在，却**零断言覆盖**——
  //   这就是它能活到全盘重做的原因。这四条不需要桌面，任何机器都能判。
  {
    auto f2h = [](float f) -> uint16_t {
      uint32_t x = 0;
      std::memcpy(&x, &f, sizeof(x));
      const uint32_t sign = (x >> 16) & 0x8000u;
      const int32_t e = (int32_t)((x >> 23) & 0xFFu) - 127 + 15;
      const uint32_t man = x & 0x7FFFFFu;
      if (e <= 0) return (uint16_t)sign;      // 本测试只用正规数
      if (e >= 31) return (uint16_t)(sign | 0x7C00u);
      return (uint16_t)(sign | ((uint32_t)e << 10) | (man >> 13));
    };
    // 1×1 的 R16G16B16A16_FLOAT（内存序 R,G,B,A，各 2 字节）
    auto decode = [&](float v) {
      unsigned char buf[8]{};
      const uint16_t h = f2h(v);
      for (int c = 0; c < 3; ++c) {
        buf[c * 2 + 0] = (unsigned char)(h & 0xFF);
        buf[c * 2 + 1] = (unsigned char)(h >> 8);
      }
      return CaptureReadPixel(buf, 8, 0, 0, true);
    };
    const CaptureRgb d05 = decode(0.05f);
    const CaptureRgb d50 = decode(0.50f);
    const CaptureRgb d90 = decode(0.90f);
    Check(L"HDR 解码：线性 0.05 → sRGB ≈63（不许被压成黑）",
          d05.r >= 56 && d05.r <= 68,
          L"实测 R=" + std::to_wstring(d05.r) + L"（旧实现给 13）");
    Check(L"HDR 解码：线性 0.5 → sRGB ≈188", d50.r >= 183 && d50.r <= 193,
          L"实测 R=" + std::to_wstring(d50.r) + L"（旧实现给 128）");
    Check(L"HDR 解码：线性 0.9 → sRGB ≈243", d90.r >= 238 && d90.r <= 248,
          L"实测 R=" + std::to_wstring(d90.r));
    // SDR 分支同样没有覆盖过：B1 曾踩过 R/B 读反（KI-054 同族），这里一并钉住。
    unsigned char bgra[4] = {10, 20, 30, 255};   // 内存序 B=10, G=20, R=30
    const CaptureRgb sdr = CaptureReadPixel(bgra, 4, 0, 0, false);
    Check(L"SDR 解码：B8G8R8A8 分量不串（B/G/R 各归其位）",
          sdr.b == 10 && sdr.g == 20 && sdr.r == 30,
          L"实测 B=" + std::to_wstring(sdr.b) + L" G=" + std::to_wstring(sdr.g) +
              L" R=" + std::to_wstring(sdr.r));
  }

  RECT work = WorkAreaForPoint(POINT{0, 0});
  bool envStatic = false;
  {
    // 隐私/CPU 判据的环境前提：桌面到底会不会自己变？
    //   本机实测有 wallpaperservice32（动态壁纸）在跑 ⇒ 桌面持续变化，"静止零帧"不可判定。
    //   照 KI-192 的做法：先量环境，再决定哪条断言能判、哪条只能如实 SKIP。
    CaptureService env;
    CaptureService::Options eopt;
    eopt.autoSuspend = false;
    std::wstring e;
    env.Start(eopt, &e);
    std::atomic<int> n{0};
    const RECT r{work.right - 300, work.bottom - 300, work.right - 100, work.bottom - 100};
    const uint64_t tk = env.Subscribe(r, [&n](const CaptureFrame&) { n.fetch_add(1); }, &e);
    Sleep(1500);
    const int frames = n.load();
    env.Unsubscribe(tk);
    Sleep(400);
    const auto es = env.stats();
    env.Stop();
    envStatic = frames <= 2;
    g_table += L"     环境探测（无标记窗，1.5s）：来帧=" + std::to_wstring(frames) +
               L" ⇒ " + (envStatic ? L"桌面静态" : L"桌面在持续变化（动态壁纸/合成）") + L"\n";
    Check(L"环境段：出帧被限到 ≤30fps（隐私上限）", frames <= 50,
          L"frames=" + std::to_wstring(frames));
    Check(L"退订后 duplication 立即释放（隐私：无订阅者不抓）", es.outputs == 0,
          L"outputs=" + std::to_wstring(es.outputs));
  }
  const int mx = work.left + 400, my = work.top + 300;
  const int dx = work.left + 1000, dy = work.top + 600;
  HWND markerA = CreateMarker(mx, my, 96, RGB(255, 0, 255));
  HWND driver = CreateMarker(dx, dy, 32, RGB(0, 255, 0));
  Check(L"夹具：标记窗 A + 驱动窗 B 创建", markerA != nullptr && driver != nullptr);
  if (!markerA || !driver) {
    WriteReport(dir, L"B7a1-test-capture.md", g_table);
    return 2;
  }
  RECT rectA{};
  GetWindowRect(markerA, &rectA);

  // ---- ① S1 成本拆分（决策闸门）----
  {
    CaptureService bench;
    CaptureService::BenchResult r96{}, r580{};
    std::wstring err;
    const auto nudge = [driver] { DxgiCapture::NudgeWindow(driver); };
    const bool ok96 = bench.BenchRegion(RECT{rectA.left, rectA.top, rectA.left + 96, rectA.top + 96},
                                        40, nudge, &r96, &err);
    Check(L"S1 96×96 成本可测", ok96, err);
    if (ok96) {
      g_table += L"     96×96: copy p50=" + Fmt(r96.copyP50) + L" p95=" + Fmt(r96.copyP95) +
                 L" / map p50=" + Fmt(r96.mapP50) + L" p95=" + Fmt(r96.mapP95) +
                 L" / 合计 p95=" + Fmt(r96.copyMapP95) + L" ms\n";
    }
    const RECT big{std::max<LONG>(work.left, rectA.left - 100), std::max<LONG>(work.top, rectA.top - 100),
                   std::min<LONG>(work.right, rectA.left - 100 + 580),
                   std::min<LONG>(work.bottom, rectA.top - 100 + 492)};
    const bool ok580 = bench.BenchRegion(big, 40, nudge, &r580, &err);
    Check(L"S1 580×492 成本可测", ok580, err);
    if (ok580) {
      g_table += L"     580×492: copy p50=" + Fmt(r580.copyP50) + L" p95=" + Fmt(r580.copyP95) +
                 L" / map p50=" + Fmt(r580.mapP50) + L" p95=" + Fmt(r580.mapP95) +
                 L" / 合计 p95=" + Fmt(r580.copyMapP95) + L" ms\n";
      const double limit = injectBreak ? 0.0 : 8.0;
      Check(L"S1 580×492 拷贝+回读 p95 ≤ 8ms（60fps 预算的一半）",
            r580.copyMapP95 <= limit, Fmt(r580.copyMapP95) + L" ms");
      // 与 B1 的 17.1ms 对照：说明"分段后"的真实成本（B1 把 vsync 等待混进去了）
      g_table += L"     对照 B1：取帧+拷贝+回读 64×64 = 17.1ms（含等待）；本口径把三段拆开\n";
    }
  }

  // ---- ② 跨屏拆分纯函数（本机单屏，用合成布局）----
  {
    std::vector<CaptureOutputInfo> two = {
        {0, RECT{0, 0, 1920, 1200}, DXGI_FORMAT_B8G8R8A8_UNORM},
        {1, RECT{1920, 0, 3840, 1200}, DXGI_FORMAT_B8G8R8A8_UNORM}};
    auto s1 = SplitRegionAcrossOutputs(RECT{1800, 100, 2100, 300}, two);
    Check(L"跨屏：跨两块屏拆成 2 段且偏移正确", s1.size() == 2 && s1[0].srcPx.right == 1920 &&
              s1[1].dstPx.left == 120 && s1[1].srcPx.left == 0,
          L"n=" + std::to_wstring(s1.size()));
    auto s2 = SplitRegionAcrossOutputs(RECT{2000, 100, 2100, 300}, two);
    Check(L"跨屏：完全在副屏 → 1 段且 output=1", s2.size() == 1 && s2[0].outputIndex == 1);
    auto s3 = SplitRegionAcrossOutputs(RECT{5000, 0, 5100, 100}, two);
    Check(L"跨屏：完全在桌面外 → 0 段", s3.empty());
    std::vector<CaptureOutputInfo> neg = {{0, RECT{-1920, 0, 0, 1080}, DXGI_FORMAT_B8G8R8A8_UNORM},
                                          {1, RECT{0, 0, 1920, 1080}, DXGI_FORMAT_B8G8R8A8_UNORM}};
    auto s4 = SplitRegionAcrossOutputs(RECT{-100, 0, 100, 100}, neg);
    Check(L"跨屏：负坐标副屏 + 跨屏 → 2 段且第一段 dst 从 0 开始",
          s4.size() == 2 && s4[0].dstPx.left == 0 && s4[0].srcPx.left == 1820 &&
              s4[1].dstPx.left == 100,
          L"n=" + std::to_wstring(s4.size()));
    std::vector<CaptureOutputInfo> overlap = {
        {0, RECT{0, 0, 1920, 1200}, DXGI_FORMAT_B8G8R8A8_UNORM},
        {1, RECT{1000, 0, 2920, 1200}, DXGI_FORMAT_B8G8R8A8_UNORM}};   // 部分重叠
    auto s5 = SplitRegionAcrossOutputs(RECT{1100, 10, 1200, 20}, overlap);
    Check(L"跨屏：重叠布局不丢段（按 output 顺序各出一段）", s5.size() == 2,
          L"n=" + std::to_wstring(s5.size()));
    auto s6 = SplitRegionAcrossOutputs(RECT{100, 100, 100, 200}, two);
    Check(L"跨屏：空区域 → 0 段", s6.empty());
  }

  // ---- ③ 服务：静止零帧 / 变化出帧 ----
  CaptureService svc;
  CaptureService::Options opt;
  opt.autoSuspend = false;   // 自动暂停依赖前台/全屏状态，门禁里改用手动 Suspend 覆盖同一状态机
  std::wstring err;
  Check(L"服务 Start", svc.Start(opt, &err), err);

  FrameSink sink;
  // ⚠ 必须用 GetWindowRect：dx/dy 是 DIP，系统按当前 DPI 换成物理像素后窗口会偏移；
  //   订阅区域与脏区都是物理像素，混用会导致"驱动窗落在订阅之外 ⇒ 全被脏区过滤跳过"（实测踩到）。
  RECT rectB{};
  GetWindowRect(driver, &rectB);
  const RECT sub{std::min(rectA.left, rectB.left), std::min(rectA.top, rectB.top),
                 std::max(rectA.right, rectB.right), std::max(rectA.bottom, rectB.bottom)};
  const uint64_t token = svc.Subscribe(sub, [&sink](const CaptureFrame& f) { sink.OnFrame(f); }, &err);
  Check(L"订阅成功（并集区域）", token != 0, err);

  // 等首帧（桌面可能还在为刚才的 nudge 出帧），然后从"稳态"开始数
  WaitFrames(sink, 0, 1200);
  Sleep(300);
  POINT cur{};
  GetCursorPos(&cur);
  g_table += L"     静止段前光标=(" + std::to_wstring(cur.x) + L"," + std::to_wstring(cur.y) +
             L") 是否在订阅内=" + (PtInRect(&sub, cur) ? L"是" : L"否") + L"\n";
  const uint64_t baseCount = sink.count.load();
  Sleep(1500);
  const uint64_t idleDelta = sink.count.load() - baseCount;
  // 本机实测（2026-10-21）：wallpaperservice32 在跑，桌面会**成段**持续变化
  //   （同一 1.5s 窗口里时而是 2 帧、时而 30fps）⇒ "静止零帧"不可判定。
  //   能机器判定的是：① 不超 30fps 上限；② 退订即释放 duplication（上面已判）。
  Check(L"静止段：1.5s 出帧 ≤ 45（30fps 上限 + 余量）", idleDelta <= 45,
        L"delta=" + std::to_wstring(idleDelta));
  Note(L"静止零帧：本机动态壁纸使桌面不成段静止 ⇒ 该项不可判定（改判限频上限 + 退订释放）");

  {
    sink.keepPixels.store(true);
    const uint64_t before = sink.count.load();
    DxgiCapture::NudgeWindow(driver);
    const bool got = WaitFrames(sink, before, 1200);
    Check(L"桌面变化 → 1.2s 内出帧", got, L"delta=" + std::to_wstring(sink.count.load() - before));
    if (got) {
      std::lock_guard<std::mutex> lk(sink.mu);
      unsigned char r = 0, g = 0, b = 0;
      RECT dr{};
      GetWindowRect(driver, &dr);
      // ⚠ sink.last.bgra 恒为 nullptr（回调期间才有效）；判定时必须用拷贝出来的 pixels。
      CaptureFrame f = sink.last;
      f.bgra = sink.pixels.data();
      const bool ok = SamplePixel(f, (dr.left + dr.right) / 2, (dr.top + dr.bottom) / 2, &r, &g, &b);
      Check(L"帧内容 = 驱动窗绿色", ok && g >= 200 && r <= 60 && b <= 60,
            L"rgb=(" + std::to_wstring(r) + L"," + std::to_wstring(g) + L"," +
                std::to_wstring(b) + L")");
    }
  }

  // ---- ④ 自反馈：标记窗设 WDA 后必须拍不到 ----
  {
    sink.keepPixels.store(true);
    const uint64_t before = sink.count.load();
    DxgiCapture::NudgeWindow(driver);
    WaitFrames(sink, before, 1200);
    int magA = -1;
    {
      std::lock_guard<std::mutex> lk(sink.mu);
      CaptureFrame f = sink.last;
      f.bgra = sink.pixels.data();
      f.stride = (f.regionPx.right - f.regionPx.left) * 4;
      magA = CountMagenta(f, rectA);
    }
    Check(L"自反馈 A 组（未排除）能拍到品红", magA > 8000, L"n=" + std::to_wstring(magA));

    const BOOL aff = SetWindowDisplayAffinity(markerA, WDA_EXCLUDEFROMCAPTURE);
    Check(L"SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) 成功", aff != FALSE);
    const uint64_t before2 = sink.count.load();
    DxgiCapture::NudgeWindow(driver);
    WaitFrames(sink, before2, 1200);
    int magB = -1;
    {
      std::lock_guard<std::mutex> lk(sink.mu);
      CaptureFrame f = sink.last;
      f.bgra = sink.pixels.data();
      f.stride = (f.regionPx.right - f.regionPx.left) * 4;
      magB = CountMagenta(f, rectA);
    }
    Check(L"自反馈 B 组（已排除）品红 = 0", magB == 0, L"n=" + std::to_wstring(magB));
    SetWindowDisplayAffinity(markerA, WDA_NONE);

    // ---- 分层窗（与真实挂件同构）：WDA 是否也能排除？----
    HWND layered = CreateLayeredMarker(rectA.left, rectA.bottom + 48, 96);
    if (!layered) {
      Check(L"分层标记窗创建", false);
    } else {
      RECT lr{};
      GetWindowRect(layered, &lr);
      const RECT lrect{lr.left, lr.top, lr.right, lr.bottom};
      auto countLayered = [&]() -> int {
        std::lock_guard<std::mutex> lk(sink.mu);
        CaptureFrame f = sink.last;
        f.bgra = sink.pixels.data();
        f.stride = (f.regionPx.right - f.regionPx.left) * 4;
        return CountMagenta(f, lrect);
      };
      const uint64_t b1 = sink.count.load();
      DxgiCapture::NudgeWindow(driver);
      WaitFrames(sink, b1, 1200);
      const int layeredBefore = countLayered();
      Check(L"分层窗未排除时能拍到品红", layeredBefore > 8000,
            L"n=" + std::to_wstring(layeredBefore));
      const BOOL aff2 = SetWindowDisplayAffinity(layered, WDA_EXCLUDEFROMCAPTURE);
      const uint64_t b2 = sink.count.load();
      DxgiCapture::NudgeWindow(driver);
      WaitFrames(sink, b2, 1200);
      const int after = countLayered();
      Check(L"分层窗设 WDA 后品红 = 0（WDA 支持分层窗）", aff2 != FALSE && after == 0,
            L"aff=" + std::to_wstring(aff2) + L" n=" + std::to_wstring(after));
      DestroyWindow(layered);
    }

    // ---- 子窗口（WDA 的 API 边界）----
    //   实测：`SetWindowDisplayAffinity` 对**子窗口**返回 FALSE（API 只支持顶层窗口）；
    //   而"分层窗口 SetParent 到普通宿主后是否仍被合成"在本夹具里是否定的（plain=0），
    //   所以**不能**用这个夹具判定自反馈。产品侧的结论另见 known-issues §63.9：
    //   挂件在生产路径里是**顶层**窗口（没有调用 MountToDesktopLayer），WDA 在顶层设成功。
    {
      HWND host = CreateMarker(rectA.left + 120, rectA.top + 120, 140, RGB(0, 255, 0));
      HWND child = CreateLayeredMarker(rectA.left + 130, rectA.top + 130, 64);
      if (!host || !child) {
        Check(L"子窗口夹具创建", false);
      } else {
        SetParent(child, host);
        ShowWindow(child, SW_SHOWNOACTIVATE);
        RECT cr{};
        GetWindowRect(child, &cr);
        const RECT childRect{cr.left, cr.top, cr.right, cr.bottom};
        auto countChild = [&]() -> int {
          std::lock_guard<std::mutex> lk(sink.mu);
          CaptureFrame f = sink.last;
          f.bgra = sink.pixels.data();
          f.stride = (f.regionPx.right - f.regionPx.left) * 4;
          return CountMagenta(f, childRect);
        };
        const uint64_t c1 = sink.count.load();
        DxgiCapture::NudgeWindow(driver);
        WaitFrames(sink, c1, 1200);
        const int plain = countChild();
        Note(L"子窗口夹具：分层子窗口在普通宿主下不可见（n=" + std::to_wstring(plain) +
             L"）⇒ 不能用它判定自反馈");
        const BOOL affChild = SetWindowDisplayAffinity(child, WDA_EXCLUDEFROMCAPTURE);
        Check(L"WDA 对子窗口返回失败（API 只支持顶层窗口）", affChild == FALSE,
              L"aff=" + std::to_wstring(affChild));
        DestroyWindow(child);
        DestroyWindow(host);
      }
    }
    sink.keepPixels.store(false);
  }

  // ---- ⑤ 手动暂停 / 恢复（自动暂停走同一状态机）----
  {
    svc.Suspend();
    Sleep(300);
    const uint64_t before = sink.count.load();
    DxgiCapture::NudgeWindow(driver);
    Sleep(700);
    Check(L"Suspend 后变化不再出帧", sink.count.load() == before,
          L"delta=" + std::to_wstring(sink.count.load() - before));
    svc.Resume();
    const uint64_t before2 = sink.count.load();
    DxgiCapture::NudgeWindow(driver);
    Check(L"Resume 后恢复出帧", WaitFrames(sink, before2, 1500),
          L"delta=" + std::to_wstring(sink.count.load() - before2));
  }

  // ---- ⑥ ACCESS_LOST 重建 ----
  {
    const uint64_t before = svc.ForceAccessLostForTest();
    Sleep(700);
    const uint64_t after = svc.stats().accessLostRebuilds;
    Check(L"强制丢弃 duplication → 重建计数 +1", after > before,
          L"before=" + std::to_wstring(before) + L" after=" + std::to_wstring(after));
    const uint64_t f0 = sink.count.load();
    DxgiCapture::NudgeWindow(driver);
    Check(L"重建后仍能出帧", WaitFrames(sink, f0, 1500),
          L"delta=" + std::to_wstring(sink.count.load() - f0));
  }

  // ---- ⑦ 长时采样：静止 3s vs 变化 3s ----
  {
    Sleep(300);
    const uint64_t s0 = sink.count.load();
    Sleep(3000);
    const uint64_t staticFrames = sink.count.load() - s0;
    Check(L"长时：3s 出帧 ≤ 90（30fps 上限 + 余量）", staticFrames <= 90,
          L"frames=" + std::to_wstring(staticFrames));
    const uint64_t s1 = sink.count.load();
    for (int i = 0; i < 10; ++i) {
      DxgiCapture::NudgeWindow(driver);
      Sleep(120);
    }
    const uint64_t changeFrames = sink.count.load() - s1;
    Check(L"长时：变化 3s 来帧 ≥3", changeFrames >= 3,
          L"frames=" + std::to_wstring(changeFrames));
  }

  {
    const auto st = svc.stats();
    g_table += L"     统计：delivered=" + std::to_wstring(st.framesDelivered) +
               L" acquired=" + std::to_wstring(st.framesAcquired) +
               L" timeouts=" + std::to_wstring(st.timeouts) +
               L" skipped=" + std::to_wstring(st.framesSkippedNoIntersect) +
               L" rebuilds=" + std::to_wstring(st.accessLostRebuilds) + L"\n";
    g_table += L"     平均：acquire=" + Fmt(st.avgAcquireMs) + L"ms copy=" + Fmt(st.avgCopyMs) +
               L"ms map=" + Fmt(st.avgMapMs) + L"ms max=" + Fmt(st.maxFrameMs) + L"ms\n";
  }


  svc.Unsubscribe(token);
  svc.Stop();

  // ---- ⑧ 服务空闲（无订阅）CPU：A4 预算的"常驻"口径 ----
  //   ⚠ 必须**在主服务停止之后**测：主服务订阅期间会持续抓帧（本机动态壁纸 30fps），
  //   混进来会把"空闲成本"测成 2%+（本轮实测踩到）。
  {
    CaptureService idleSvc;
    std::wstring e;
    idleSvc.Start(opt, &e);
    Sleep(400);   // 让 worker 确认"无订阅"并释放 duplication
    const double c0 = ProcessCpuMs();
    Sleep(2000);
    const double c1 = ProcessCpuMs();
    const double pct = (c0 >= 0 && c1 >= 0) ? (c1 - c0) / 2000.0 * 100.0 : -1.0;
    Check(L"服务空闲（无订阅）2s CPU ≤ 0.5%（A4 预算）", pct >= 0 && pct <= 0.5,
          Fmt(pct) + L"%");
    idleSvc.Stop();
  }
  DestroyWindow(markerA);
  DestroyWindow(driver);

  g_table += L"\n# 汇总: checks=" + std::to_wstring(g_checks) + L" fail=" +
             std::to_wstring(g_bad) + L"\n";
  WriteReport(dir, L"B7a1-test-capture.md", g_table);
  Log::Info(L"test-capture 结束: checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

}  // namespace mf
