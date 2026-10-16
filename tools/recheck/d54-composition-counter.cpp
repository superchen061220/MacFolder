// Measure the semantics of DwmGetCompositionTimingInfo().cRefresh -- the suspect found by D54 gate 0.
//
// Why this must be measured separately (a real "fixture that stays green" case):
//   D54 used "difference of cRefresh between two consecutive frames" as the number of
//   refresh periods a picture stayed on screen (1 = ideal, >=2 = a visible hitch).
//   Gate 0 (revert to the old WM_TIMER pacing) was SUPPOSED to turn those assertions red,
//   but everything stayed green: the difference was exactly 1 in the broken build too.
//   Two possible explanations:
//     (a) cRefresh counts DEMAND-DRIVEN compositions -- DWM does not compose while the
//         desktop is static, so it only ticks when we submit new content => the difference
//         is always 1, independent of how long a picture was displayed => the metric is FAKE;
//     (b) cRefresh ticks per vblank, and "always 1" has some other cause.
//   => Do not guess: measure. If it does not advance during a 300ms idle desktop, it is (a).
//
// ASCII-ONLY ON PURPOSE: cl.exe reads this file under the OEM code page (936 here), so a
//   non-ASCII byte whose second byte is 0x5C breaks the following escape sequence
//   (measured: C2017 "unknown escape sequence" + C3688 bogus text suffix).
//
// Usage: cl /nologo /EHsc /std:c++17 d54-composition-counter.cpp dwmapi.lib && d54-composition-counter.exe
#include <windows.h>
#include <dwmapi.h>

#include <cstdio>

static unsigned int Refresh() {
  DWM_TIMING_INFO ti{};
  ti.cbSize = sizeof(ti);
  if (FAILED(DwmGetCompositionTimingInfo(nullptr, &ti))) return 0u;
  return ti.cRefresh;
}

int main() {
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  const double toMs = 1000.0 / (double)f.QuadPart;
  DWM_TIMING_INFO ti0{};
  ti0.cbSize = sizeof(ti0);
  const double period = SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti0))
                            ? (double)ti0.qpcRefreshPeriod * 1000.0 / (double)f.QuadPart
                            : 0.0;
  printf("qpcRefreshPeriod = %.3f ms\n", period);

  // [1] idle desktop for 300ms: how much does cRefresh advance?
  const unsigned int a0 = Refresh();
  Sleep(300);
  const unsigned int a1 = Refresh();
  printf("[1] idle 300ms          : cRefresh %u -> %u (delta %u; per-vblank would be ~36)\n",
         a0, a1, a1 - a0);

  // [2] tight loop of 30 DwmFlush calls
  const unsigned int b0 = Refresh();
  LARGE_INTEGER s, e;
  QueryPerformanceCounter(&s);
  for (int i = 0; i < 30; ++i) DwmFlush();
  QueryPerformanceCounter(&e);
  const unsigned int b1 = Refresh();
  printf("[2] DwmFlush x30 tight  : %.1f ms elapsed, cRefresh delta %u\n",
         (double)(e.QuadPart - s.QuadPart) * toMs, b1 - b0);

  // [3] DwmFlush + Sleep(10) x30 (~300ms+)
  const unsigned int c0 = Refresh();
  for (int i = 0; i < 30; ++i) { DwmFlush(); Sleep(10); }
  const unsigned int c1 = Refresh();
  printf("[3] DwmFlush+Sleep x30  : cRefresh delta %u\n", c1 - c0);

  printf("\nHow to read:\n");
  printf("  [1] delta ~36 => cRefresh ticks per vblank => it CAN serve as a present-hold metric.\n");
  printf("  [1] delta 0 (while [2] ~30) => DEMAND-DRIVEN composition counter => the D54\n");
  printf("      present-hold metric was FAKE (always 1) and had to be replaced by the\n");
  printf("      frame-interval distribution.\n");
  return 0;
}
