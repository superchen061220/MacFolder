#pragma once
// MacFolder · probe/CoexistScan.h
// 「共存进程记录」—— B1 卡片承诺的零额外工作量项（为 F19/F20 留数据）。
//
// 背景：设计-v4 §F.3 风险表点名「与现有桌面工具冲突」是 Z 序路线的主要外部风险，
//   但 F19（Z 序降级开关）/ F20（同类工具共存检测）均**缓议**。
//   批次计划 v4/v5 §0.0 f/l 的结论是：B1 **只**留"共存进程记录"进探针日志，
//   B6 **不再**承接完整化 —— 目的是既拿到真实环境数据，又不制造"骨架即终态"的错觉。
//
// 纪律（附录 C / 全局硬约束）：
//   · **纯只读**：进程快照 + 窗口归属查询；不打开进程句柄、不读他人内存、
//     不注入输入、不 SetWindowPos 他人窗口、不 hook。
//   · 本模块只负责"记录事实"，不提示、不干预 —— 提示归 F20（缓议）。
//
// ⚠ 已知判据局限（必须与结论一起读）：
//   · 按**进程名**匹配，改名/中文别名/绿色版会漏；
//   · UWP/Store 应用宿主是 ApplicationFrameHost.exe，按名匹配**必然误报**（KI-033 同源），
//     故本表**不收 UWP 应用**；
//   · "拥有 WorkerW 的非 explorer 进程"是**经验判据**（桌面层工具的常见特征），
//     不是充分条件 —— 只能作为线索，不能当结论。

#include <windows.h>

#include <string>
#include <vector>

namespace mf {

// 单个命中（已知同类工具）
struct CoexistTool {
  std::wstring exeName;   // 实际进程名（原样大小写）
  DWORD pid = 0;
  std::wstring why;       // 为什么判定它是同类工具（可追溯到文档出处）
};

// 拥有 WorkerW 的非 explorer 进程（经验判据，线索而非结论）
struct WorkerOwner {
  std::wstring exeName;
  DWORD pid = 0;
  int workerCount = 0;
};

struct CoexistReport {
  std::vector<CoexistTool> tools;        // 命中的已知同类工具
  std::vector<WorkerOwner> workerOwners; // 非 explorer 且拥有 WorkerW 的进程
  int procsScanned = 0;                  // 扫描到的进程总数
  int workerWsSeen = 0;                  // 枚举到的 WorkerW 总数
};

// 只读扫描。可在任何批次安全调用（不产生副作用）。
CoexistReport ScanCoexistTools();

}  // namespace mf
