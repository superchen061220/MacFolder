#pragma once
// MacFolder · ui/DesktopGrid.h
// B4i 切片 2：**只读**查询桌面图标网格步长（不挂载、不注入、不读写他人进程内存）。
//
// 契约唯一真源：
//   · [设计-v6 §3「拖动落点（桌面网格吸附）」] 拖动中自由跟手、松手吸附到桌面格点
//   · [设计-v6 §7.7] 步长真源 = 桌面 `SysListView32` 的 `LVM_GETITEMSPACING`；
//     注册表 `IconSpacing` **不足以**推出网格（实测纵向差 34px：纵向还要容纳名称行）
//   · [B4i-计划 §S2] 句柄发现链 / 超时保护 / DPI 归一 / 进程内缓存 / 失败回退
//
// 三条硬约束（本模块的全部风险都在这里）：
//   ① **只读**：只发 `LVM_GETITEMSPACING`（无副作用查询）。不跨进程写内存、不 hook、不注入输入
//      —— 守设计-v6 §1.2 与附录 C 第 1/2 条。⚠ 不用 `LVM_GETITEMPOSITION`（要跨进程写指针）。
//   ② **必须带超时**：`SendMessageTimeoutW` + `SMTO_ABORTIFHUNG`，避免 explorer 忙时把本进程挂死
//      （B4i-计划 §R5）。跨进程 `SendMessage` 无超时会永久阻塞，这是本项目明确的红线。
//   ③ **失败必须显式回退且不得静默**：返回 `fromShell=false`，由调用方用固定常量，
//      并在日志与证据里明写"回退"（B4i-计划 §R4）。

#include <windows.h>

namespace mf {

// 桌面图标网格步长（**物理像素**），以及它是否真的来自 Shell。
struct GridStep {
  int cx = 0;              // 横向步长（px）
  int cy = 0;              // 纵向步长（px）
  bool fromShell = false;  // true = 来自 LVM_GETITEMSPACING；false = 回退常量
};

// 回退常量（B4i-计划 §R4）：96×96 DIP@96dpi。**刻意与挂件同尺寸**，
//   因为回退时"按格对齐"已不可能，取"不重叠"这一更保守的语义。
//   ⚠ 它是 DIP 值，落屏前须按 dpi 换算（见 FallbackStepForDpi）。
constexpr int kFallbackStepDip = 96;

// DIP → 物理像素（与 LayoutEngine::ScaleDip 同一套四舍五入口径，避免两处不一致）
int GridDipToPx(int dip, UINT dpi);

// 按 DPI 换算的回退步长
GridStep FallbackStepForDpi(UINT dpi);

// 只读查询桌面图标间距。
//   dpi：挂件所在显示器的 DPI。查询到的 px 值会先按**主屏 DPI** 折成 DIP、
//        再按 dpi 换回 px —— 于是多屏不同 DPI 下也能得到"该屏的格宽"（B4i-计划 §S2 第 4 点）。
//   返回：true = fromShell 有效；false = 查询失败，out 已填回退值（调用方须照用并记日志）。
bool QueryDesktopIconSpacing(UINT dpi, GridStep* out);

// ---- B4j（用户需求）：挂件收起态尺寸 = 桌面图标**格口**尺寸 ----
// 只读查询挂件收起态应有的边长（物理像素，按挂件所在屏 dpi 归一）。
//   真源与 QueryDesktopIconSpacing 相同（LVM_GETITEMSPACING 的格口步长）：
//   一个挂件恰好占一格桌面网格 —— 与吸附语义完全一致（用户方案 A，2026-10-15 确认）。
//   查询失败时回退 96 DIP（与旧契约 UI-v3 §6「收起 96×96」一致），不静默：out.fromShell=false。
//   纵向步长通常含"名称行"空间（实测本机 95×128），格口本来就比图形大 —— 这是刻意的。
bool QueryWidgetIconSizePx(UINT dpi, int* outPx, bool* fromShell);

// ---- B4k（D23 · 用户需求）：挂件收起态块 = 桌面图标**图形**尺寸（不含标签行）----
// 只读读注册表 `HKCU\Software\Microsoft\Windows\Shell\Bags\1\Desktop\IconSize`
//   （用户在桌面右键→查看→图标大小 改的就是它；规格值 16/32/48/96 px@96dpi）。
//   ⚠ 与 B4j 格口查询是**两个真源、两个语义**：
//     · 图形（本函数）= 挂件块的视觉大小（用户 2026-10-15 截图诉求"再小一点"）；
//     · 格口（QueryWidgetIconSizePx）= **吸附步长**（B4i）。
//     块比格口小 ⇒ 吸附仍按格口对齐，块在格内左上对齐锚点（与桌面图标同位关系）。
//   换算：规格值 × dpi/96（四舍五入，与 GridDipToPx 同口径）。
//   查询失败回退 48（桌面"中等图标"默认）→ 按 dpi 换算。返回 true = 读到了注册表。
bool QueryDesktopIconGraphicSizePx(UINT dpi, int* outPx, bool* fromRegistry);

// 供探针：注入图形规格值（-1 = 取消注入，恢复真注册表读取）。
//   与 SetDesktopGridForTest 同风格：只影响本进程查询结果，不改任何系统状态。
void SetDesktopIconGraphicForTest(int specPx);

// 缓存控制：桌面网格极少变，进程内缓存一次；DPI/显示器变更时调用方应 Invalidate。
void InvalidateDesktopGridCache();

// 供探针：注入"上次查询结果"以做可判定断言（不改任何系统状态）。
//   传 fromShell=false 表示"模拟查询失败"，用于验证回退分支。
void SetDesktopGridForTest(int cx, int cy, bool fromShell);

}  // namespace mf
