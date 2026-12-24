#pragma once
#include <windows.h>

namespace mf::folder_detail {
  // ---- B7c 热点③（2026-10-20）：ULW 提交用的 GDI 资源按**尺寸**复用 ----
  //   原先每帧 GetDC/CreateCompatibleDC/CreateDIBSection 各一次 + 三处删除。
  //   这些对象只在尺寸变化时重建；`UpdateLayeredWindow` 返回前会读走 memDC 内容，
  //   跨帧复用安全。**销毁窗口/析构时必须释放**（见 ReleaseSubmitResources）。
  //   ⚠ 所有权：三者都由本对象持有，非空即"已创建"。
struct SubmitSurface {
  HDC screenDc = nullptr;
  HDC dibDc = nullptr;
  HBITMAP dibBmp = nullptr;
  HGDIOBJ dibOld = nullptr;   // SelectObject 的前一个对象（销毁前必须选回）
  void* dibBits = nullptr;    // DIB 像素基址（CreateDIBSection 给出，归 bmp 所有）
  int dibW = 0;
  int dibH = 0;
  void Release(HWND hwnd);
};

}  // namespace mf::folder_detail
