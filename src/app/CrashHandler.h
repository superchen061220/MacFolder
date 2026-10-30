#pragma once
// MacFolder · app/CrashHandler.h
// 2026-10-30（KI-263）：未捕获异常的**最小可用**落地 —— 崩溃时写 minidump。
//
// 为什么需要（此前全仓 0 命中 SetUnhandledExceptionFilter / MiniDumpWriteDump）：
//   本程序是常驻托盘挂件，崩溃后进程直接消失、托盘图标留下一个"僵尸"，用户只能描述
//   "它不见了"。历史上出现过 0xC0000409（std::terminate）与 SEGV，两次都靠日志逐行推。
//   `--test-crash` 那条门禁测的是 **A5「强杀后配置零丢失」**，与崩溃可观测性无关 ——
//   名字容易让人以为这条线已经覆盖（见 known-issues §88.3）。
//
// 口径：
//   · 只写**进程内**信息（MiniDumpNormal + WithThreadInfo），不带完整内存 ⇒ 单份通常几十~几百 KB；
//   · 落在 `%LOCALAPPDATA%\MacFolder\crash\`（不用 Roaming：不进漫游配置、不跟用户走）；
//   · 保留最近 3 份，**清理发生在下次启动**（不在崩溃路径上做文件枚举，那时栈和堆都可能不可信）；
//   · 处理器内**不分配堆、不调用 Log**（崩溃线程可能正持有 Log 的 mutex）。

namespace mf {

// 安装处理器（幂等）。同时清理上次运行遗留的旧 dump。
void InstallCrashHandler();

// dump 目录（诊断/测试用）。返回 false = 取不到 %LOCALAPPDATA% 与临时目录。
bool CrashDumpDir(wchar_t* out, int cap);

// 保留份数（便于测试断言与文档引用）
constexpr int kKeepCrashDumps = 3;

}  // namespace mf
