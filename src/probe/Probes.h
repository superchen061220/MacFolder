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

// ---- B2′（外壳服务）----

// --probe-icons=<目录>：20 异构条目逐个导出 PNG + 解析耗时表
int RunProbeIcons(const std::wstring& outDir);

// --probe-shortcuts=<目录>：.lnk 解析表（目标/参数/工作目录/描述/图标位置）
int RunProbeShortcuts(const std::wstring& outDir);

// --test-launch=<次数>：程序内 API 启动 N 次 + 进程快照核对（默认 100）
int RunTestLaunch(int count);

// ---- B4（窗口/网格/展开收起 · M3a）----

// --test-layout=<目录>：几何/分页/DPI/边缘避让矩阵的**可判定判定表**（B4 切片 1）。
// 与其他探针不同：它的结论本身就是对错，故**退出码有意义**（0 = 全部断言通过；2 = 有 FAIL），
// 并内含"负向自证"（故意用错误期望值跑断言，必须报红）。
// injectBreak=true（CLI：`--test-layout-break`）：**故意把期望值改错**，用于门禁 0 的
// 「这套判定表真的会红吗」证明 —— tools/b4-selftest.ps1 会断言此模式必须 exit≠0 且报告含 FAIL。
int RunTestLayout(const std::wstring& outDir, bool injectBreak = false);

// --test-render=<目录>：**渲染器像素自证**（B4 切片 2）。
// 渲染到内存（预乘 BGRA）→ 逐状态落 PNG + 断言"圆角透明/图标有内容/文字排上/徽标出现"。
// **不创建窗口、不抓屏**，故与附录 C.2 红线①（绝不落盘屏幕像素）无冲突。
// 退出码：0 = 全部断言通过；2 = 有 FAIL。injectBreak=true（`--test-render-break`）为门禁 0 负向证明。
int RunTestRender(const std::wstring& outDir, bool injectBreak = false);

// --test-widget=<目录>：**真窗口 + LayoutEngine + Renderer 的集成自证**（B4 切片 3）。
// 断言：收起态 96 DIP、展开态 = 包围盒 324×440、锚点不动、命中表四态（图标块/格/面板/窗外）、
// 窗口不被搬到 (0,0)（KI-055 回归）、静止零重绘、越界翻页收窄。
// 退出码：0 = 全部断言通过；2 = 有 FAIL。自带负向自证（故意错 → 必须报红）。
int RunTestWidget(const std::wstring& outDir);

// ---- B5（拖放与排序 · M3b）----
// --test-drop=<目录>：A2（拖入 ≤300ms + 落盘）+ A11（面板内排序 50 次零丢失 + 落盘顺序）
//   + A15（条目菜单 6 项与项序 + 移除引用连带删 owned 副本 + 落盘）。退出码 0 = 全过，2 = 有 FAIL。
// injectBreak=true（`--test-drop-break`）为门禁 0 的负向证明。
int RunTestDrop(const std::wstring& outDir, bool injectBreak = false);
// --test-undo=<目录>：A14（连续 ≥3 次破坏性操作后逐步还原 + 落盘正确），
//   且**逐条覆盖设计-v6 §7.9.1 的三条边界用例**（正常还原 / 目标已删还原 / 目标仍在按 effect 反做）。
int RunTestUndo(const std::wstring& outDir, bool injectBreak = false);

// ---- B6（持久化与多文件夹 · M3c）----
// --test-config=<目录>：**配置契约自证**（KI-032 / KI-038 / KI-039 的验收落点）
//   ① settings 全字段的默认值 / 非法值回落（原值入日志）；
//   ② folders[] 多文件夹往返 + positions/items 不串味；
//   ③ schema 1→2 迁移：先备份 `.bak-v1`、monitor/x/y → positions、appearance.theme → settings.theme、
//      非首个文件夹的 theme 丢弃；迁移后 Save 写回 schema 2；
//   ④ 三类对抗输入（坏 schema / 缺字段 / 空 folders）都有**定义好的**行为；
//   ⑤ 原子写留下 `.bak`（上一版本），且不残留 `.tmp`。
//   退出码 0 = 全过；2 = 有 FAIL。injectBreak（`--test-config-break`）= 门禁 0。
int RunTestConfig(const std::wstring& outDir, bool injectBreak = false);

// --test-app=<目录>：app 层的可判定部分（A13 + 菜单冻结 + 自启开关）
//   热键解析/格式化/注册/冲突、自启值写入与清除（独立值名，不动真实自启项）、
//   托盘 6 项与面板 7 项的项数/项序、新建文件夹的 id/name 分配、网格文本解析。
int RunTestApp(const std::wstring& outDir, bool injectBreak = false);

// --test-crash=<目录>：A5「强杀 10 次后零丢失」。
//   父进程反复启动 `--save-loop` 子进程并在随机时刻 TerminateProcess，
//   每次之后 Load 配置：必须解析成功、字段完整、无 `.tmp` 残留。
int RunTestCrash(const std::wstring& outDir, bool injectBreak = false);

// --test-crashdump=<目录>：KI-263 的守护 —— 崩溃时**真的**产出可用的 minidump。
//   做法：本进程设 `MF_CRASH_DUMP_DIR=<目录>`，再 spawn 自己 `--crash-test`（子进程继承环境），
//   等它异常退出后检查 ① 退出码 = 0xC0000005 ② 目录里出现 .dmp ③ 文件头 = "MDMP" 且大小合理。
//   为什么必须 spawn 子进程：崩溃不可在同进程内断言（进程没了）。
int RunTestCrashDump(const std::wstring& outDir);

// --save-loop=<目录>：A5 的子进程模式（无限原子写，等父进程强杀）。
int RunSaveLoop(const std::wstring& dir, const std::wstring& readyEvent, bool delayedStart);

// ---- B6b（设置面板 · M3d）----
// --test-settings=<目录>：A24 的机器可判部分 ——
//   ① 三组/九行的**结构与文案**（逐行对照 UI-v8 §5.1 A 表，含四处"写而不读"提示）；
//   ② 逐字段读写往返 + 落盘（改即落盘）+ 重启保持；
//   ③ `glassStrength` 0–100 ↔ 0–1 的**唯一换算点**（越界收窄）；
//   ④ 定位：4 角 × 工作区矩阵，窗口完整可见（先右侧、再左翻、最后 clamp）；
//   ⑤ 三入口：托盘 / 面板菜单 / 收起态图标（右键菜单分派 = 面板菜单）。
//   退出码 0 = 全过；2 = 有 FAIL。injectBreak（`--test-settings-break`）= 门禁 0。
int RunTestSettings(const std::wstring& outDir, bool injectBreak = false);

// ---- B7a-1（抓帧常驻化 · M4-1a）----
// --test-capture=<目录>：B7a-1 五条验收的机器可判部分 ——
//   ① S1 成本拆分（96×96 / 580×492 的 copy/map 分段计时）；
//   ② 静止零帧、变化出帧（帧内容 = 标记窗颜色）；③ 自反馈 A/B（WDA_EXCLUDEFROMCAPTURE）；
//   ④ Suspend/Resume 与 ACCESS_LOST 重建；⑤ 跨屏拆分纯函数（合成布局矩阵）。
//   退出码 0 = 全过；2 = 有 FAIL。injectBreak（`--test-capture-break`）= 门禁 0。
int RunTestCapture(const std::wstring& outDir, bool injectBreak = false);

// ---- B7a-2（材质链 · M4-1b）----
// --test-material=<目录>：CPU 材质链的机器可判部分 —— 模糊（降方差/边界 clamp）、
//   饱和度（1.0 不变 / 0 灰度 / 1.45 增彩）、圆角距离、三尺寸耗时（96/524×436/580×492）。
//   退出码 0 = 全过；2 = 有 FAIL。injectBreak（`--test-material-break`）= 门禁 0。
int RunTestMaterial(const std::wstring& outDir, bool injectBreak = false);
// 2026-10-22：GPU 液态玻璃内核的出图对照探针（CPU 版 vs GPU 版 vs 无折射版）
int RunProbeGpuGlass(const std::wstring& outDir);

// --probe-dcomp-show=<目录>：DComp 可见性证明（D64 遗留门禁；G1）。
int RunProbeDcompShow(const std::wstring& outDir);

// --probe-desktop-snapshot=<目录>：C1 背景源探针（2026-10-25）。
//   验证 PrintWindow(Progman/WorkerW) 能否作为“面板背后的壁纸+图标”源：
//   ① 非黑帧；② 不含 owner=Progman 的标记窗；③ 同帧 BitBlt 能看到标记；④ 多屏矩阵。
//   退出码 0 = 全部通过；2 = 失败（落盘对照图）。
int RunProbeDesktopSnapshot(const std::wstring& outDir);

// --probe-glass-snapshot=<目录>：D77 桌面宿主快照背板的视觉 A/B（2026-10-25）。
//   同一块面板出四张图：真实桌面 / 模糊背板 / 有背板上屏 / 无背板上屏，
//   并断言「背板真的进了着色器」「色散在跑」「无背板时无色散」。
int RunProbeGlassSnapshot(const std::wstring& outDir, bool injectBreak = false);

// ---- B7a-2 复检：用真实抓帧服务 + 真实渲染器出一帧 PNG（不依赖屏幕 Z 序）----
// --dump-widget=<目录>：输出 widget-backdrop.png / widget-nobackdrop.png
int RunDumpWidget(const std::wstring& outDir);

}  // namespace mf
