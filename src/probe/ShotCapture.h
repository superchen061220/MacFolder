#pragma once
// MacFolder · probe/ShotCapture.h
// 程序内截屏（复用 DxgiCapture 的桌面复制）—— 供 --probe-shots 产出验收截图。
//
// 为什么不用 PowerShell/截图工具：
//   · 本机 ACP=936，原生程序 stdout 走管道会按 GBK 解码（已知教训）；
//   · 更重要的是**可复现**：截图必须由被测程序自己抓、自己写盘、自己报告尺寸与哈希，
//     否则"这张图是谁截的、截的哪一版"无法自证。
//
// 纪律：只读屏幕像素（等同 --probe-duplication 已经在做的事），不注入输入、不动他人窗口。

#include <windows.h>

#include <string>
#include <vector>

namespace mf {

// 把屏幕 region（屏幕坐标）抓成一帧并写成 PNG（WIC 编码）。
// 返回 false 时 err 给出原因（调用方决定是否 FAIL）。
bool CaptureRegionToPng(HWND ctxWindow, const RECT& region, const std::wstring& outPath,
                        std::wstring* err);

// 只抓帧、不编码（供像素 A/B 自证用）。输出 BGRA8。
// ⚠ **每次调用都会新建并销毁一个 DXGI duplication**。实测（B1 复检，2026-10-12）：
//   在同一进程里对同一个 output **反复 Init/Shutdown**，会拿到**全 0 的空帧**
//   （A/B 两帧逐位相同 → 差异 0，看起来像"窗口没进画面"，实际是夹具坏了）。
//   对照实验：常驻同一个 DxgiCapture 反复抓，结果正常（差异 40000/67600）。
//   ⇒ **需要连续多帧 A/B 对照时，请自己持有 DxgiCapture 并调用 CaptureBgra()**，
//     不要反复调用本函数。本函数只适合"一次性抓一帧"。
bool CaptureRegionToBgra(const RECT& region, std::vector<unsigned char>* bgra, int* w, int* h);

// 把一帧 BGRA8 编码成 PNG 写盘（供"自证通过后再写盘"的流程用）
bool WriteBgraToPng(const std::vector<unsigned char>& bgra, int w, int h,
                    const std::wstring& outPath, std::wstring* err);

// 去掉路径两侧引号并转成绝对路径（本程序 argv 里可能带引号）
std::wstring NormalizePath(std::wstring_view in);

}  // namespace mf
