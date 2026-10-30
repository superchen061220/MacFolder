#pragma once
// MacFolder · probe/ProbeDispatch.h
// 2026-10-30（KI-272）：探针/诊断入口的分发契约。
//
// 两个实现（编译期二选一）：
//   · src/probe/ProbeDispatch.cpp   —— MF_WITH_PROBES=ON（默认），真实分发 30 个开关；
//   · src/app/NoProbeDispatch.cpp   —— MF_WITH_PROBES=OFF，识别到探针开关就明确拒绝。
//
// ⚠ 产品版**不能**静默把 `--test-widget` 当成"正常启动"（那是 KI-208 的老毛病：
//   单独传 --test-render-break 会静默起主程序、挂住两分钟）。所以拒绝实现返回 handled=true。

#include "common/CmdLine.h"

namespace mf {

// 返回 true  = 已处理（*outRc 有效，调用方不要再跑 RunApp）；
// 返回 false = 不是探针/诊断调用，交给 RunApp。
bool DispatchProbe(const CmdLine& cl, int* outRc);

}  // namespace mf
