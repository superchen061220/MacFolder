#pragma once
// MacFolder · probe/Probes.h
// B1：四支探针的统一入口。口径见设计-v4 §6.2（A 组机器可判 / B 组人工可判）。

namespace mf {

struct ProbeContext;   // 前置声明，内部实现细节

// 返回进程退出码：0 = 探针跑完（不管结论是支持还是不支持）
int RunProbeDesktopLayer();
int RunProbeDuplication();
int RunProbeDwmBackdrop();
int RunProbeGlassChain();

}  // namespace mf
