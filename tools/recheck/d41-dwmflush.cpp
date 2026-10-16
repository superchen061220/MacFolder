// 量 DwmFlush() 在**紧循环**里是否真的按 vsync 节流。
//
// 为什么要单独量：D35 的注释声称"一次唤醒连推 5 帧 ⇒ 60 帧动画 190ms 冲完"，
//   即"紧循环里 DwmFlush 不按 vsync 阻塞"。这个结论若成立，就无法用"循环 + DwmFlush"
//   做帧节拍；若只是当时测量方式的问题，则这是最干净的节拍方案。
//   ⇒ 不采信注释，直接量。
//
// 用法：cl /nologo /EHsc /std:c++17 d41-dwmflush.cpp dwmapi.lib && d41-dwmflush.exe
#include <windows.h>
#include <dwmapi.h>

#include <cstdio>

int main() {
  // 先预热（首次调用可能包含初始化开销）
  DwmFlush();
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  const double toMs = 1000.0 / (double)f.QuadPart;

  const int N = 30;
  double total = 0.0, mn = 1e9, mx = -1e9;
  printf("紧循环连续调用 DwmFlush() x %d：\n", N);
  for (int i = 0; i < N; ++i) {
    QueryPerformanceCounter(&a);
    DwmFlush();
    QueryPerformanceCounter(&b);
    const double ms = (double)(b.QuadPart - a.QuadPart) * toMs;
    total += ms;
    if (ms < mn) mn = ms;
    if (ms > mx) mx = ms;
    if (i < 12) printf("  #%02d  %.2f ms\n", i, ms);
  }
  printf("  ...\n");
  printf("  平均 %.2f ms  最小 %.2f ms  最大 %.2f ms  合计 %.1f ms\n",
         total / N, mn, mx, total);
  printf("\n判读：若平均 ≈ 8.3ms（120Hz 周期）⇒ DwmFlush **能**做 vsync 节拍；\n");
  printf("      若平均 ≪ 8.3ms ⇒ 紧循环里它不节流（D35 注释成立）。\n");
  return 0;
}
