# 固定模式（Fixed Mode）Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 MacFolder 新增「固定模式（Fixed Mode）」，支持按文件夹独立设置与全局默认配置，使大玻璃面板常驻桌面层（不置顶、不拦截窗外点击、不抢焦点、可拖动空白区定位、重启直接保持大面板展开），同时保持既有缩放模式行为与全部门禁全绿。

**Architecture:** 在 `ConfigStore` 沿用 schema 3 新增全局 `Settings::windowMode`（`"zoom"|"fixed"`）与单文件夹 `FolderConfig::windowMode`（`""` 跟随全局或显式覆盖）；在 `SettingsWindow` 升级分段控件以支持 2 段/3 段并在「行为」组新增「窗口模式」；在 `FolderWindow` 增加 `fixedMode_` 状态机（预建窗即时展开、无 `captureFallback_`、大面板空白区拖动反推锚点、分页点点击优先、右键菜单动态切换）；在 `main.cpp` 接通启动、设置联动、单文件夹切换回滚、`collapseAfterLaunch` 排除与热键分流，并补齐配置/设置/应用/窗口探针断言与 `run-gate.ps1` 期望数。

**Tech Stack:** C++20 / Win32 / Direct2D / CMake + Ninja / MSVC (`/W4` 零警告) / PowerShell 门禁探针。

**Spec:** [2026-12-29-fixed-mode-design.md](../specs/2026-12-29-fixed-mode-design.md)

## Global Constraints

- 沿用 ConfigStore schema 3，向后兼容旧 `folders.json`（缺失 `windowMode` 默认 `"zoom"`，文件夹缺失默认空串跟随全局）。
- 遵守项目硬约束：不注入真实鼠标/键盘、不动他人窗口、不注册全局钩子、不擅写自启动。
- Release（`build\bin\MacFolder.exe`）与 slim（`build-slim\bin\MacFolder.exe`）双构建 `/W4` 零警告，且 `check-build-modes.ps1` 通过。
- 固定模式下保持桌面层（不置顶）、保留 `WS_EX_NOACTIVATE`、不挂 `captureFallback_` 拦截窗外点击。
- 仅修改本任务相关文件，不回滚或触碰工作区已有的其他未提交改动。

## Review Focus

1. **旧配置 / 非法 `windowMode` 容错**：配置文件缺失 `windowMode` 或写入非法值（如 `"floating"`）时，`settings.windowMode` 规范化为 `"zoom"`，`folder.windowMode` 规范化为 `""`，不报错不丢数据。
2. **多文件夹混用（一个固定、一个缩放）**：修改全局默认模式只影响 `folder.windowMode.empty()` 的文件夹，已显式覆盖的文件夹不受影响；热键不隐藏或收起固定窗口。
3. **固定模式下内部条目拖拽 / 拖出面板**：去掉常驻 `captureFallback_` 后，`SyncCapture()` 仍须在 `idrag_.active` 期间持有捕获并在取消/松手后干净释放，避免拖到窗外丢 `WM_LBUTTONUP`。
4. **大面板空白区拖动与分页点点击不冲突**：多页固定面板上点击底部分页圆点必须优先触发 `SetPage`，不得被空白区拖动吞掉；大面板拖动松手不触发桌面网格吸附且夹入工作区。
5. **落盘失败回滚**：在设置面板切换「窗口模式」或在文件夹右键菜单切换固定/缩放模式时，若 `SaveAtomic` 失败，内存配置与窗口模式必须无损回滚到上次成功状态。

---

### Task 1: ConfigStore 与 SettingsWindow（配置层 + 2 段设置控件）

**Files:**
- Modify: `src/config/ConfigStore.h`
- Modify: `src/config/ConfigStore.cpp`
- Modify: `src/ui/SettingsWindow.h`
- Modify: `src/ui/SettingsWindow.cpp`

**Interfaces:**
- Produces (`ConfigStore.h`):
  - `Settings::windowMode` (`std::wstring = L"zoom"`)
  - `FolderConfig::windowMode` (`std::wstring`, 空串 = 跟随全局)
  - `std::wstring NormalizeWindowMode(const std::wstring& v, bool allowEmpty);`
  - `std::wstring EffectiveWindowMode(const Settings& settings, const FolderConfig& folder);`
  - `bool IsFixedWindowMode(const Settings& settings, const FolderConfig& folder);`
- Produces (`SettingsWindow.h`):
  - `SettingField::WindowMode`（`SettingFieldName` 返回 `L"windowMode"`）
  - `SettingsWindow::RowId::kRowWindowMode`（置于「行为」组首位，`kRowGrid` 之后、`kRowCollapse` 之前，`kRowCount` 12→13）

- [ ] **Step 1: 扩展 `ConfigStore` 结构体与纯函数**
  在 `ConfigStore.h/.cpp` 新增 `Settings::windowMode` 与 `FolderConfig::windowMode`，实现 `NormalizeWindowMode` / `EffectiveWindowMode` / `IsFixedWindowMode`；`ParseSettings` 与 `SettingsToJson` 读写 `windowMode`；`ParseFolder` 优先读 `appearance.windowMode` 兼容顶层 `windowMode`，写盘非空时写入 `appearance.windowMode`；`NormalizeAppConfig` 规范化非法值；保持 `schema = 3`。
- [ ] **Step 2: 扩展 `SettingsWindow` 支持 2 段/3 段控件与 `kRowWindowMode`**
  在 `SettingsWindow.h/.cpp` 新增 `SettingField::WindowMode` 与 `kRowWindowMode`（组 `1`，标签 `L"窗口模式"`，`Kind::Segment`）。抽离行级分段辅助函数（返回每行段数 2 或 3 与各段文案：`kRowTheme` 3 段 `深色/浅色/自动`，`kRowGrid` 3 段 `3×3/4×4/5×4`，`kRowWindowMode` 2 段 `缩放/固定`），统一更新 `Paint`、鼠标点击命中、`HandleKeyDown` 循环、`FieldForRow`、`ValueOf`、`SetValue`、`SetSegmentIndex`。

---

### Task 2: FolderWindow 固定模式状态机、大面板拖动、分页点点击与右键菜单

**Files:**
- Modify: `src/ui/FolderWindow.h`
- Modify: `src/ui/FolderWindow/InteractionState.h`
- Modify: `src/ui/FolderWindow.cpp`
- Modify: `src/ui/FolderWindow/ExpansionAndKeys.cpp`
- Modify: `src/ui/FolderWindow/Messages.cpp`
- Modify: `src/ui/FolderWindow/DpiAndPosition.cpp`
- Modify: `src/ui/FolderWindowB5.cpp`

**Interfaces:**
- Produces (`FolderWindow.h`):
  - `bool fixedMode() const;`
  - `bool SetFixedMode(bool on, bool immediate = false);`
  - `void FocusForHotkey();`
  - `void SetPositionCommittedHook(std::function<void()> hook);`
  - `static constexpr int kPanelMenuToggleFixedMode = 209;`
  - `std::vector<std::wstring> PanelMenuLabelsForState() const;`（动态文案：`L"切换为缩放模式"` / `L"切换为固定模式"`；`PanelMenuLabels()` 保持静态 8 项真源）

- [ ] **Step 1: 增加固定模式状态与建窗前即时展开路径**
  在 `FolderWindow.h` / `FolderWindow.cpp` / `ExpansionAndKeys.cpp` 新增 `fixedMode_`、`SetFixedMode(bool on, bool immediate)`、`ExpandImmediateForFixed()` / `CollapseImmediate()`、`FocusForHotkey()`。
  - `Create()` 前若已设 `fixedMode_=true`，则 `expanded_=true`，首绘直接布局为展开态且不挂 `captureFallback_`、保留 `WS_EX_NOACTIVATE`、启动 `StartProcessPolling()` 与背板订阅。
  - `fixedMode_` 为真时：`SetExpanded(false)` 返回 `false`，`ToggleExpand()` 无动作，`OnKeyDown(VK_ESCAPE)` 不收起，`WM_LBUTTONDOWN` 的 `HitPart::None` 与 `WM_CAPTURECHANGED` 不收起。
  - `SyncCapture()` 条件更新为 `drag_.active || idrag_.active || (captureFallback_ && !contextMenuOpen_)`，确保无常驻捕获时内部排序与拖出仍稳定持捕并释放。
- [ ] **Step 2: 分页点点击优先 + 固定模式大面板空白区拖动 + 位置恢复**
  - 在 `InteractionState.h` 的 `DragState` 增加 `bool panelDrag = false;`、`RECT startPanel{};`、`double anchorCenterOffX = 0.0;`、`double anchorCenterOffY = 0.0;`。
  - `WM_LBUTTONDOWN` 命中 `HitPart::Panel` 且非生长/收缩动画时，先检测 `layout_.dotCenters`（最多 20 个，命中半径 `max(8 DIP, dotRadius + 4 DIP)`），命中则调用 `SetPage(i)` 返回。
  - 否则在 `fixedMode_` 下启动大面板拖动；`WM_MOUSEMOVE` 按 `startPanel + (dx, dy)` 夹入 `WorkAreaForPoint`，按 `anchorCenterOffX/Y` 反推 `lastPos_` 并 `RelayoutAndRedraw(true)` + `FollowBackdrop()`；`WM_LBUTTONUP` 若 `panelDrag` 且 `wasDrag` 则不吸附小图标格点并触发 `positionCommitted_()`，未拖动则不触发 `ToggleExpand()`。
  - `RestorePosition` 在 `fixedMode_` 下仅做工作区夹取不做 `SnapThenClamp`。
- [ ] **Step 3: 面板右键菜单新增固定/缩放切换项**
  在 `FolderWindow.h` 与 `FolderWindowB5.cpp` 新增 `kPanelMenuToggleFixedMode = 209`，`PanelMenuLabels()` 扩展为 8 项（紧跟 `L"展开/收起"` 之后放 `L"切换为固定模式"`），`ShowPanelMenu()` 在 `fixedMode_` 时将 `kPanelMenuToggle` 置为 `MF_GRAYED` 并使用 `PanelMenuLabelsForState()` 的动态切换文案，`InvokePanelMenuItem` 将 `kPanelMenuToggleFixedMode` 转发给 `panelMenu_` 回调。

---

### Task 3: `main.cpp` 生命周期、设置联动、菜单切换与热键接线

**Files:**
- Modify: `src/main.cpp`

**Interfaces:**
- Consumes: Task 1 (`EffectiveWindowMode`, `IsFixedWindowMode`, `SettingField::WindowMode`) & Task 2 (`SetFixedMode`, `fixedMode`, `FocusForHotkey`, `SetPositionCommittedHook`, `kPanelMenuToggleFixedMode`).

- [ ] **Step 1: 启动建窗、新建文件夹与位置保存接线**
  - `CreateWidget` 在 `w->Create(...)` 前按 `IsFixedWindowMode(app->store.cfg.settings, folder)` 调用 `w->SetFixedMode(isFixed, true)`；安装 `SetPositionCommittedHook` 保存并原子落盘位置。
  - 两条新建文件夹路径（面板菜单与托盘）保持 `nf.windowMode` 为空串，使新文件夹继承全局模式。
- [ ] **Step 2: `collapseAfterLaunch`、右键菜单切换与 `ApplySettingsChange` 接线**
  - 条目启动成功回调：仅当 `collapseAfterLaunch && !w->fixedMode()` 时收起。
  - `kPanelMenuToggleFixedMode`：按当前有效模式翻转为 `L"fixed"` 或 `L"zoom"`，写入 `folder->windowMode`，调用 `Persist`；失败回滚旧值并弹气泡，成功则调用 `w->SetFixedMode(newFixed, false)` 并弹状态反馈气泡。
  - `ApplySettingsChange` 新增 `SettingField::WindowMode` 分支：遍历文件夹，仅刷新 `folder.windowMode.empty()` 的对应窗口。
- [ ] **Step 3: `WM_HOTKEY` 按模式分流**
  - 若存在缩放模式窗口，按现有逻辑仅对缩放模式窗口切换显隐；对固定模式窗口永不隐藏/收起，确保可见并对首个固定模式窗口调用 `FocusForHotkey()`。

---

### Task 4: 回归探针、门禁期望更新与双构建验证

**Files:**
- Modify: `src/probe/ProbeB6.cpp`
- Modify: `src/probe/ProbeSettings.cpp`
- Modify: `src/probe/ProbeWidget/DirectionAndRelayout.cpp`
- Modify: `src/probe/ProbeWidget/KeyboardAndPaging.cpp`
- Modify: `tools/recheck/run-gate.ps1`

- [ ] **Step 1: 更新并扩充 4 支探针断言**
  - `ProbeB6.cpp`：`test-config` 新增 `windowMode` 往返、默认值、非法值归正、旧配置兼容、单文件夹覆盖/继承测试；`test-app` 更新面板菜单 8 项冻结清单并新增动态切换文案与多文件夹混用测试。
  - `ProbeSettings.cpp`：更新 13 行结构对照、写而不读行改用 `SettingsWindow::kRowCoexist` / `kRowPortable`，新增 2 段「窗口模式」点击、键盘切换、落盘与失败回滚断言。
  - `ProbeWidget`: 新增固定模式断言（预建窗即时展开无动画、无 `captureFallback_`、外点与 `Esc` 不收起、大面板空白区拖动移动位置且不收起、分页点点击翻页、切回缩放模式恢复外点收起）。
- [ ] **Step 2: 编译 Release + slim 并校验门禁**
  - 运行 `tools\build-b1.cmd Release` 与 `tools\build-b1.cmd slim`，确认 `/W4` 零警告。
  - 运行 `--test-config`、`--test-app`、`--test-settings`、`--test-widget`、`--b5-test-drop`，核对实际通过计数并同步更新 `tools/recheck/run-gate.ps1` 的 `Expect`。
  - 运行 `pwsh -NoProfile -File tools\recheck\check-build-modes.ps1` 与全量门禁 `tools/recheck/run-gate.ps1`，确认正例全绿、破坏组全红。
