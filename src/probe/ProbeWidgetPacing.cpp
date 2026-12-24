#include "probe/ProbeWidgetPacing.h"
#include "ui/FolderWindow.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace mf::probe {
namespace {

// "可见位移"阈值（进度单位）：0.0015 ≈ 0.41px @275px 面板。
//   为什么用它来区分"抖动"与"合法停顿"：低于它的位移用户看不见，那一帧不重绘是**契约要求**
//   （静止零重绘），不是缺陷；而≥它的位移在用户眼里是"正在动"，此时停发才是顿。
constexpr double kVisibleStep = 0.0015;

double Quantile(std::vector<double> v, double q) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  int i = (int)(q * (double)(v.size() - 1) + 0.5);
  if (i < 0) i = 0;
  if (i > (int)v.size() - 1) i = (int)v.size() - 1;
  return v[(size_t)i];
}

}  // namespace

PacingMetrics EvalPacing(const FolderWindow& w, double vsyncMs) {
  PacingMetrics m;
  m.frames = w.frameSampleCount();
  if (m.frames < 2) return m;
  std::vector<double> ivs, movingIvs, steps;
  double sum = 0.0;
  for (int i = 1; i < m.frames; ++i) {
    const FolderWindow::FrameSample p = w.frameSample(i - 1);
    const FolderWindow::FrameSample c = w.frameSample(i);
    const double iv = c.intervalMs;
    const double d = std::fabs(c.progress - p.progress);
    ivs.push_back(iv);
    steps.push_back(d);
    sum += iv;
    if (d >= kVisibleStep) {
      ++m.moving;
      movingIvs.push_back(iv);
      if (vsyncMs > 0.0 && iv > 1.5 * vsyncMs) ++m.judder;
    } else if (vsyncMs > 0.0 && iv > 1.5 * vsyncMs) {
      ++m.pause;
    }
  }
  m.intervalMean = ivs.empty() ? 0.0 : sum / (double)ivs.size();
  m.intervalMedian = Quantile(ivs, 0.5);
  m.intervalP90 = Quantile(ivs, 0.9);
  m.movingMedian = Quantile(movingIvs, 0.5);
  // 位移比只作诊断：只统计**两侧都可见**的相邻对（亚像素对的比值不是"看得见的抖动"）。
  std::vector<double> ratios;
  for (size_t i = 1; i < steps.size(); ++i) {
    if (steps[i] >= kVisibleStep && steps[i - 1] >= kVisibleStep) {
      ratios.push_back(std::max(steps[i], steps[i - 1]) / std::min(steps[i], steps[i - 1]));
    }
  }
  m.stepMedian = Quantile(ratios, 0.5);
  m.stepP90 = Quantile(ratios, 0.9);
  return m;
}

// 抖动率：可见运动样本里"停发超过 1.5 个刷新周期"的占比；无可见运动样本时返回 -1
double JudderRate(const PacingMetrics& m) {
  if (m.moving <= 0) return -1.0;
  return (double)m.judder / (double)m.moving;
}

std::wstring PacingStr(const PacingMetrics& m) {
  return L"frames=" + std::to_wstring(m.frames) + L" 抖动=" + std::to_wstring(m.judder) + L"/" +
         std::to_wstring(m.moving) + L" 合法停顿=" + std::to_wstring(m.pause) + L" 间隔 均值=" +
         std::to_wstring((int)(m.intervalMean * 100) / 100.0) + L"ms 中位=" +
         std::to_wstring((int)(m.intervalMedian * 100) / 100.0) + L"ms 运动样本中位=" +
         std::to_wstring((int)(m.movingMedian * 100) / 100.0) + L"ms 位移比中位=" +
         std::to_wstring((int)(m.stepMedian * 100) / 100.0) + L" P90=" +
         std::to_wstring((int)(m.stepP90 * 100) / 100.0);
}

// ---- D54：把逐帧样本落盘（供离线分析"长间隔出现在哪一段"）----
// 为什么需要它（实测踩到的混淆）：**动画尾段是亚像素沉降**，`Animator::AdvanceTo` 的
//   "进度无实质变化（<0.0005）⇒ 本帧不重绘"会让那一小段的**间隔天然变长**（15~30ms）——
//   那不是抖动，是"画面本来就没变"。若不把这段分开看，判据会把"合法的尾部跳过"算成"顿"，
//   于是**修好的版本也会红**（本轮第二次门禁 0 的控制组就是被这个混淆打红的，如实留痕）。
//   ⇒ 落盘原始序列，让"长间隔发生在第几帧 / 当时 progress 是多少"可复核，而不是靠推断。
void DumpPacingTrace(const std::wstring& dir, const std::wstring& name, const FolderWindow& w) {
  std::wstring path = dir + L"\\" + name;
  std::wstring s = L"# i  intervalMs  progress  (D54 逐帧样本)\n";
  wchar_t b[128];
  for (int i = 0; i < w.frameSampleCount(); ++i) {
    const FolderWindow::FrameSample f = w.frameSample(i);
    swprintf_s(b, L"%3d  %9.3f  %10.6f\n", i, f.intervalMs, f.progress);
    s += b;
  }
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  if (bytes > 0) {
    std::string u((size_t)bytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u[0], bytes, nullptr, nullptr);
    DWORD wrote = 0;
    WriteFile(h, u.data(), (DWORD)u.size(), &wrote, nullptr);
  }
  CloseHandle(h);
}
}  // namespace mf::probe
