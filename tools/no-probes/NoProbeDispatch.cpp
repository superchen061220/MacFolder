// MacFolder · tools/no-probes/NoProbeDispatch.cpp
// 2026-10-30（KI-272）：**瘦身构建**（MF_WITH_PROBES=OFF）的探针分发实现。
//
// 为什么放在 tools/ 而不是 src/：
//   src/ 下的 .cpp 会被 CMake 的 GLOB_RECURSE 全部编进来。这个文件在默认构建里
//   要么和 probe/ProbeDispatch.cpp 定义撞车（LNK2005），要么被 #if 剔成空 TU ——
//   而项目的依赖自检把 "#deps 0" 判成 "stale binary" 并让构建 exit 9（实测两次）。
//   所以它只由 CMake 在 OFF 分支**显式**加入。
//
// 为什么是"明确拒绝"而不是"返回 false"：
//   返回 false 会让 `--test-widget` 落进 RunApp ⇒ **静默启动主程序**，
//   用户以为门禁在跑、其实只是开了个挂件（KI-208 的老毛病，实测挂住 2 分钟）。
//   所以只要命令行里有探针开关（CmdLine::IsProbeRun 的前缀判定），就直接报错退出。

#include <windows.h>

#include "common/Log.h"
#include "probe/ProbeDispatch.h"

namespace mf {

bool DispatchProbe(const CmdLine& cl, int* outRc) {
  if (!outRc) return false;
  if (!cl.IsProbeRun()) return false;

  // 提示要给出**两条可执行的出路**，而不是只说"不支持"
  Log::Error(L"此构建不含探针（编译时 MF_WITH_PROBES=OFF）：--test-* / --probe-* 不可用");
  Log::Error(L"  需要探针/门禁：用默认构建（tools\\build-b1-novcvars.cmd，即 MF_WITH_PROBES=ON）");
  Log::Error(L"  只想正常运行：去掉探针开关，直接启动本程序");
  *outRc = 2;
  return true;
}

}  // namespace mf
