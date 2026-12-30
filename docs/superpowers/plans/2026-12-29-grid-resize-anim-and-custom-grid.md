# 自定义网格大小与网格切换动画 Implementation Plan

**Goal:** 支持 `2–8` 列 × `1–6` 行自定义网格容量（含设置面板 4 段切换与列/行步进控件），并为展开态（含固定模式）的网格容量变更增加 `300ms` 临界阻尼弹簧平滑过渡动画。

**Spec:** [2026-12-29-grid-resize-anim-and-custom-grid-design.md](../specs/2026-12-29-grid-resize-anim-and-custom-grid-design.md)

## Tasks
1. **LayoutEngine + ConfigStore（48 格上限与通用 `CxR` 校验）**
   - `src/ui/LayoutEngine.h/.cpp`：新增 `kMaxCellsPerPage = 48`、`kMinGridCols = 2`、`kMaxGridCols = 8`、`kMinGridRows = 1`、`kMaxGridRows = 6`、`IsValidGrid`、`TryParseGridText`、`FormatGridText`、`NormalizeGridText`；将 `LayoutResult::cells` 扩至 `48` 并更新布局边界；保留 D79 单页收行。
   - `src/config/ConfigStore.cpp`：`ParseSettings`、`ParseFolder`、`NormalizeAppConfig` 统一走 `NormalizeGridText`，合法 `2..8 x 1..6` 往返，`9x9` 等非法值照旧回落 `3x3` / 空串。
2. **SettingsWindow（4 段网格容量 + 自定义列×行步进控件）**
   - `src/ui/SettingsWindow.h/.cpp`：`Kind` 新增 `Stepper`，`RowId` 在 `kRowGrid` 后新增 `kRowCustomGrid`（`kRowCount` 13→14，96 DPI 高度 676px）；`kRowGrid` 升级 4 段（`3×3 / 4×4 / 5×4 / 自定义`）；`kRowCustomGrid` 绘制 `[ - | N列 | + ] [ - | M行 | + ]` 两组步进胶囊并支持鼠标点击、键盘调整、独立自定义编辑态与落盘失败回滚。
3. **Animator + FolderWindow + Renderer（`AnimKind::Resize` 弹簧过渡动画）**
   - `src/ui/Animator.h/.cpp`：新增 `AnimKind::Resize`（标称 `300ms` 临界阻尼弹簧，视觉位移判停，连点从当前帧无缝重起）。
   - `src/ui/FolderWindow.h/.cpp`、`Animation.cpp`、`LayoutAndHitTest.cpp`、`Presentation.cpp`、`Messages.cpp`、`ExpansionAndKeys.cpp`：`SetGrid(GridSpec g, bool animate = false)`，展开态 `animate=true` 且面板几何变化时记录 `resizeFromRect_` / `resizeToRect_` 并启动 `AnimKind::Resize`（固定并集画布 + `viewportF` 亚像素插值）；`main.cpp` 的 `ApplySettingsChange(SettingField::Grid)` 传 `animate=true`。
   - `src/ui/Renderer.h`、`Renderer.cpp`、`PanelContainer.cpp`、`ExpandedItems.cpp`：`RenderInput` 增加 `resizeAnim` / `resizeProgress`，放开翻页滑动 `capacity <= kMaxCellsPerPage`，`Resize` 期间玻璃面板严格按 `viewportF` 绘制，条目在面板圆角内平滑裁剪与柔和落位，绝不误入 9 格微预览分支。
4. **探针、门禁与 GPT 审查**
   - 更新 `ProbeB6.cpp`、`ProbeSettings.cpp`、`ProbeLayout.cpp`、`ProbeWidget/KeyboardAndPaging.cpp` 与 `tools/recheck/run-gate.ps1`。
   - 双构建（Release + slim）`/W4` 零警告、`check-build-modes.ps1`、门禁全绿 + GPT 只读代码审查。
