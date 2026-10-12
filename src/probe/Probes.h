#pragma once
// MacFolder · probe/Probes.h
// B1：四支探针的统一入口。口径见设计-v4 §6.2（A 组机器可判 / B 组人工可判）。

#include <string>

namespace mf {

struct ProbeContext;   // 前置声明，内部实现细节

// 返回进程退出码：0 = 探针跑完（不管结论是支持还是不支持）
int RunProbeDesktopLayer();
int RunProbeDuplication();
int RunProbeDwmBackdrop();
int RunProbeGlassChain();

// --probe-shots=<目录>：产出验收截图（收起态 / 被普通窗口覆盖 / 托盘通知区）。
// 由被测程序自己抓帧写盘，保证"这张图是哪一版"可自证；不注入任何键鼠输入。
int RunProbeShots(const std::wstring& outDir);

}  // namespace mf
