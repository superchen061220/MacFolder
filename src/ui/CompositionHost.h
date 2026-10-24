#pragma once
// MacFolder · ui/CompositionHost.h
// **DComp 呈现层**（D64，2026-10-22，用户「可以接受」放弃桌面层挂载）。
//
// 为什么换掉 `UpdateLayeredWindow`：
//   ULW 是"每次重绘提交一整张 DIB + 自己维护 HDC/DIB + 自己算位置"的老路。它带来的问题
//   在缺陷台账里占了一大片（KI-055 位置被搬走 / KI-056 GDI 不写 alpha / 低效的整幅 memcpy）。
//   DComp 把合成、vsync、裁剪、变换交给系统，我们只需要"把像素放进一张 surface"。
//
// 结构（S2 阶段只接内容层，玻璃层在 S3 叠上来）：
//   hwnd (WS_EX_NOREDIRECTIONBITMAP)
//     └─ root visual
//          ├─ glass visual   （S3：GpuGlass 输出的纹理）
//          └─ content visual （本文件：CPU 渲染器输出的透明背景 BGRA）
//
// 刷新方式：`IDCompositionSurface::BeginDraw` → 拿到底层 D3D11 纹理 → 上传 → EndDraw → Commit。
//   ⚠ 只在内容真的变化时调用（静止帧不重传），否则等于把 ulw 的开销换个名字。
//   ⚠ 像素必须是**预乘 alpha**（渲染器输出就是），否则边缘会发白/发光。

#include <windows.h>

#include <cstdint>
#include <string>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11Texture2D;

namespace mf {

class CompositionHost {
 public:
  CompositionHost() = default;
  ~CompositionHost();
  CompositionHost(const CompositionHost&) = delete;
  CompositionHost& operator=(const CompositionHost&) = delete;

  // 需要窗口已创建且 exstyle 含 WS_EX_NOREDIRECTIONBITMAP。
  bool Init(HWND hwnd, std::wstring* err);
  void Shutdown();
  bool ready() const;

  // 上传并呈现内容层（预乘 BGRA8，top-down，stride = w*4）。
  // 返回 false = 不可用/失败（调用方应记日志，不要静默当作"画面就是这样"）。
  bool PresentContent(const uint8_t* bgra, int w, int h);

  // ---- G4（2026-10-23）：玻璃层（GPU 直渲，叠在内容层**之下**）----
  //   坐标系：root = 窗口客户区；玻璃 visual 用 SetOffset 定位在窗口内。
  //   双缓冲同款：两块固定 1024² 虚拟 surface 交替，A 被 DWM 合成时画 B。
  ID3D11Device* device();            // 共享设备（GpuGlass InitOnDevice / 背板上传用）
  ID3D11DeviceContext* context();
  //   呈现一帧玻璃：GPU 侧已渲好（GpuGlass 自己的 RT），这里只做
  //   BeginDraw → CopySubresourceRegion（内容层同款、已在 G1 验证安全的 DComp tile 操作）
  //   → EndDraw。玻璃 surface 尺寸 = 玻璃尺寸（状态切换时重建，非逐帧）。
  //   Commit 随 PresentContent 统一。
  bool PresentGlassFrame(const uint8_t* bgraPremul, int w, int h);
  void SetGlassOffset(int x, int y); // 玻璃 visual 在窗口内的位置（客户区坐标）

  const std::wstring& lastError() const;

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace mf
