#pragma once
// MacFolder · probe/DxgiCapture.h
// B1：DXGI 桌面复制的**共享封装** —— 三支探针都要"抓一帧、读一块区域"。
// 抽出来的原因：B1 实测踩过三个坑，集中在一处修，避免每支探针各踩一遍：
//   ① 本机桌面是 **HDR（R16G16B16A16_FLOAT）**，按 4 字节 BGRA 读会得到垃圾 → 必须按格式分支；
//   ② `AcquireNextFrame` 只送"有变化"的帧 → 不强制桌面变化会反复拿到陈旧帧（实测均色 187/188/196）；
//   ③ `DuplicateOutput` 在不同 adapter/output 上成败不同 → 要遍历找一个真正能复制的。

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <string>
#include <vector>

namespace mf {

class DxgiCapture {
 public:
  struct Sample {
    double r = 0, g = 0, b = 0;   // 区域平均色（0–255）
    double variance = 0;          // 亮度方差（用于判断"有没有结构"）
    int n = 0;                    // 采样像素数
    bool hdr = false;             // 源格式是否 HDR
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  };

  ~DxgiCapture();

  // 找一个能 DuplicateOutput 的 output 并建好 duplication
  bool Init();
  void Shutdown();

  bool ready() const { return dup_ != nullptr; }
  const std::wstring& adapterName() const { return adapterName_; }
  const std::wstring& outputName() const { return outputName_; }
  DXGI_FORMAT outputFormat() const { return outputFormat_; }

  // 抓一帧并统计 region（屏幕坐标）的平均色与方差。失败返回 false。
  bool SampleRegion(const RECT& region, Sample* out);

  // 只做 AcquireNextFrame + ReleaseFrame（不拷贝、不回读）。
  // 用于把"取帧"与"回读"的耗时分开 —— B7a-1 需要知道 60fps 预算花在哪一段：
  //   实测（B1）：整段"取帧+区域拷贝+回读 64×64"平均约 39ms，其中回读是主要开销；
  //   产品端若把效果链全程留在 GPU（不回读），成本结构完全不同。
  bool AcquireOnly();

  // 抓一帧并统计"品红像素"数（R≥240、G≤24、B≥240），同时可给出包围盒。
  // 用于自反馈 A/B 对照。
  bool CountMagenta(const RECT& region, int* magentaCount, int* totalCount, RECT* box,
                    DXGI_FORMAT* fmt);

  // 强制桌面产生一次变化（把给定窗口挪 1px 再挪回）。
  // 不传窗口时用 SendInput 之外的办法：这里只做 Sleep，靠调用方给窗口。
  static void NudgeWindow(HWND hwnd);

  // 抓一帧并返回指定区域的像素（**统一输出 BGRA8**，供截图用）。
  //   · 源帧是 HDR(R16G16B16A16_FLOAT) 时按 base-read 分支解码后降到 8bit；
  //   · 源帧是 8bit 时直接搬。
  // 注意：本机**逐帧格式不稳定**（实测 12 帧中 4 HDR / 8 SDR），故必须按帧格式分支。
  bool CaptureBgra(const RECT& region, std::vector<unsigned char>* bgra, int* w, int* h);

 private:
  bool CaptureToStaging(const RECT& region, ID3D11Texture2D** staging, D3D11_MAPPED_SUBRESOURCE* map,
                        int* w, int* h, DXGI_FORMAT* fmt);

  ID3D11Device* dev_ = nullptr;
  ID3D11DeviceContext* ctx_ = nullptr;
  IDXGIOutputDuplication* dup_ = nullptr;
  IDXGIAdapter* adapter_ = nullptr;
  IDXGIOutput* output_ = nullptr;
  std::wstring adapterName_;
  std::wstring outputName_;
  DXGI_FORMAT outputFormat_ = DXGI_FORMAT_UNKNOWN;
};

// DXGI_FORMAT 的可读名
const wchar_t* DxgiFormatName(DXGI_FORMAT f);

}  // namespace mf
