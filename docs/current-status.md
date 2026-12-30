# MacFolder 当前审查报告与状态（2026-12-29）

> **本文定位**：当前唯一的未决问题与验收待办总清单。历史审查/审计报告保留当时现场与复现过程；**所有已验证修复的条目已移出 §1 归入 §2**，不再混在待办中。
> **最新验证基线**：Batch 4–14，涵盖 CI 双模式校验、崩溃时尝试刷出日志、REV-14/15/16/18 架构维护、Batch 7–11 边界修复、2026-12-29 审查发现 `R261229-01..06`（Batch 12）、Batch 13 审计发现 `B13-01..06` 及 Batch 14 审计发现 `B14-01..06` 全部闭环。最新双构建 `/W4` 零警告。

## 0. 结论速览（2026-12-29 清点后）

- **已解决 28 项**（REV-01、02、04–08、11–14、16–23、25–29、31–34），原 34 项待办剩余 **6 项**。
- **当前剩余 6 项分布**：
  - **P1（阻断）：0 项**
  - **P2（待实机/外部环境验收）：3 项**（REV-03、REV-09、REV-10，均无已知阻塞代码缺陷）
  - **P3（低优先架构/维护债）：1 项**（REV-15）
  - **P3（已拍板暂缓/接受）：2 项**（REV-24、REV-30）
- **决策落地**：[D78、D79、D80](decisions-v4.md) 全部落地（A4 按私有工作集 ≤40 MiB 验收、单页网格收掉末尾空行、保持便携包与可选安装）。

### 最新构建与门禁快照（2026-12-30）

正式 Release（`build\bin\MacFolder.exe`）与 `build-slim` 均构建成功，两个版本的 `/W4` 编译警告均为 0；`check-build-modes.ps1` 双模式校验全部通过（Release 含探针 exit 0、slim 拒绝探针 exit 2、无 `CaptureService` 启动依赖）。

| 构建 | SHA-256 | 探针行为验证 |
|---|---|---|
| Release（`build`） | `57EC4524FCD8B92CA11E8AFCDA2A129D9735B6848B6F52915E8A4991A9863D86` | 含探针，13 支正例 + 3 支破坏组全量门禁 ALL GREEN |
| slim（`build-slim`） | `A2969529DF6030C467D57281FA1C65D9A12842830DE9D652072DB7FA9EB1AABF` | 拒绝探针，按预期退出 2 |

- **全量门禁（提交前全量校验 · `precommit`）**：13 支正例共 **1,245 项 ALL GREEN**（`test-widget` 362/0、`test-render` 249/0、`test-layout` 92/0、`b5-test-drop` 91/0、`b5-test-undo` 62/0、`test-config` 85/0、`test-app` 81/0、`test-crash` 21/0、`test-crashdump` 6/0、`test-settings` 119/0、`test-material` 39/0、`test-capture` 34/0、`probe-glass-snapshot` 4/0），3 支破坏组（`b5-test-drop-break` / `b5-test-undo-break` / `probe-glass-snapshot-break`）均如期报红；`check-build-modes.ps1` 3/3 PASS；日志见 [ANIM-scale-gate-precommit-20261230-1333.log](evidence/ANIM-scale-gate-precommit-20261230-1333.log)。
- **slim 15s 资源冒烟**：收起态私有工作集峰值 `14.816 MiB` / CPU `0.0000%`；展开态私有工作集峰值 `22.555 MiB` / CPU `0.4142%`（较上轮 `0.7250%` 降 42.9%，低于 0.5% 目标；正式 300s 基准已于 2026-12-30 按用户决定暂缓，必要时再补测）。

---

## 1. 当前未解决 / 待验收清单（仅剩 6 项）

### P2：待实机与外部环境验收（3 项）

| 编号 | 状态 | 位置 | 剩余缺口与验收方式 |
|---|---|---|---|
| **REV-09** | 待验证 | [B8 验收清单](B8-验收清单-20261130.md)、[tools/bench.ps1](../tools/bench.ps1) | ① **正式 300s 静置 A4 基准（暂缓，2026-12-30 用户决定）**：耗时过长先跳过，15s 冒烟已达标（收起 `14.816 MiB` / 展开 `22.555 MiB`、CPU `0.4142%`），后续确有必要（如资源相关改动或发布前）再按原命令补跑：`pwsh -NoProfile -File tools/bench.ps1 -Slim -ResourcesOnly -Seconds 300 -Tag A4`；② **真机人工场景**：A1（`--test-launch=100`）、A6/A12/A18（双屏/高 DPI/四边贴边截图矩阵）、A9（Win+D/全屏/UAC）、A10（正常退出后托盘图标消失观察）、真实热键冲突、真实网络断连与拔盘、实际安装目录升级演练。 |
| **REV-03** | 待验证 | `src/ui/Renderer/FrameDispatch.cpp` | 四向短描边已落地，当前壁纸同位像素中位数对比度达 `15.58 / 12.15 / 10.29 / 7.63`；仅剩多张极端亮/花壁纸与多显示器的肉眼可读性抽查。 |
| **REV-10** | 待验证 / 观察 | `.github/workflows/windows-smoke.yml`、`tools/recheck/run-gate.ps1` | CI 已配置 Release 和 slim 双构建、配置与布局冒烟及 `check-build-modes.ps1` 校验。本地已补跑 `test-crash` 和 `test-crashdump`，均通过。仅待托管运行器实跑，并继续观察高负载下 D54 抖动率偶发超过 3% 的情况。 |

### P3：低优先架构与维护债（1 项，不影响当前功能）

| 编号 | 状态 | 位置 | 说明 |
|---|---|---|---|
| **REV-15** | 维护项 | `src/ui/Renderer.cpp`、`src/ui/SettingsWindow.cpp` | D2D 工厂已按 UI 线程共享，最后一个持有者同步释放。仅剩按 D74 保留的 `--dcomp` / Legacy 编译面。 |

### P3：已拍板暂缓 / 接受（2 项，登记不改）

| 编号 | 状态 | 位置 | 说明 |
|---|---|---|---|
| **REV-24** | 暂缓 | `src/ui/FolderWindow/LayoutAndHitTest.cpp` | 固定动画画布与 10 DIP 外投影边距使透明外框命中落在 `None`（KI-298，已决定不改）。 |
| **REV-30** | 已接受 | `docs/evidence/`、`.git/` | 已归档历史日志并精简 `README.md`；保留现有跟踪证据且不重写 Git 历史。 |

### 附：已知轻微工程边界（非缺陷）

- **崩溃时尾部缓冲日志（已修复）**：完成 minidump 并关闭句柄后，`TryFlushOnCrash` 用 `try_lock` 尝试刷出 250 ms 批量窗口内的日志。锁不可用（包括持锁线程自身崩溃或其他线程持锁）或无日志文件时直接放弃，不等待日志锁。
- **`known-issues.md` 外部/延后项**：仅剩 `KI-017`（HTML 样板无障碍，有意延后）与 `KI-019`（本机无关软件 DeskBox 的残留自启项，由用户自行决定）。

---

## 2. 已解决项与核验依据（已从待办清理）

### 2.1 2026-12-26 ~ 12-28 解决并清理的 28 项 REV

| 编号 | 解决摘要与核验依据 |
|---|---|
| **REV-01** | `run-gate.ps1` 期望计数已对齐，含 `test-config` 77 项、`b5-test-drop` 74 项、`test-app` 76 项、`test-settings` 97 项、`test-crashdump` 4 项。13 支正例共 1,145 项，实测结果见 §0。 |
| **REV-02** | `ProbeGlassSnapshot.cpp` 按截图实际尺寸映射夹取、棋盘同像素开关色散取差、UTF-8 报告；正例 4/0，负例仅 `GS-03` 报红（4/1）。 |
| **REV-04** | 后台复制单文件失败时汇总首个文件名与失败数提示用户，`b5-test-drop` 73/0。 |
| **REV-05** | `main.cpp` 备用热键 ID 预注册，冲突不落盘，落盘失败释放新键并保留原可用热键。 |
| **REV-06** | `SettingsWindow.cpp` 在 `ShowAt` 后增加 180ms 失焦保护窗（鼠标按下仍立即关闭），`ProbeSettings.cpp` 增 2 条回归断言（`settings` 97/0，负向自证 97/2）。 |
| **REV-07** | 新增只读列举脚本 `tools/list-owned-backups.ps1` 提供跨重启备份找回入口（不盲删/不自动覆盖属安全约束）。 |
| **REV-08** | `ConfigStore.cpp` 原子临时名按目标文件名派生 + `CREATE_NEW`，恢复按对应数字后缀匹配，`test-config` 75/0。 |
| **REV-11** | `Log.cpp` 改 250ms 批量刷盘（Warn/Error 即刷），并将脱敏、时间戳、UTF-8 转换与 `OutputDebugStringW` 移至 `g_mu` 锁外，锁内双重校验一致性。 |
| **REV-12** | `FolderWindow.h` 的窗口测试入口、菜单注入和形变测试状态按 `MF_WITH_PROBES` 隔离，`check-build-modes.ps1` 退出 0。 |
| **REV-13** | `main.cpp` 移除 `g_app`，统一托盘与管道动作分派；关于对话框从可执行文件 VERSIONINFO 读取版本号。 |
| **REV-14** | `FolderWindow.h` 移除 5 个实现层头文件，改用前向声明和独立实现，切断相关间接依赖。 |
| **REV-16** | CMake 显式列出 55 个核心源文件和 48 个探针源文件，slim 仅追加拒绝探针的入口。 |
| **REV-17** | 补齐 16/20 项渲染矩阵、收起中心位移断言、剪贴板/落盘故障注入、4 图标截图夹具与独立启动 3/3 校验。 |
| **REV-18** | 新建和改名统一调用 `SetDisplayName`，保留独立标签及 schema v3 兼容字段 `onboardingDone`、`sourceMode`、`sourcePath` 并注明用途。 |
| **REV-19** | `ConfigStore.cpp` 拒绝相对 `APPDATA`，回退 `LocalAppData`，均不可用时提示并中止启动。 |
| **REV-20** | `LayoutEngine.cpp` 分页点半径夹取计入 `1.15×` 活动放大，96/120/144/192 DPI 几何断言通过（`layout` 89/0）。 |
| **REV-21** | `ExpandedItems.cpp` 对有效目标缺图标绘制文档轮廓，夹具区分取图失败与路径失效（`render` 233/0）。 |
| **REV-22** | D79 拍板并落地：单页按条目数收掉末尾空行、多页保持配置行数；布局/渲染/样板/文档全部同步。 |
| **REV-23** | `SettingsWindow.cpp` 随浅/深/自动主题绘制，与挂件共用系统主题查询（`settings` 97/0）。 |
| **REV-25** | `Log.cpp` 与命令行新增 `--redact-paths` 路径脱敏开关（默认关闭）。 |
| **REV-26** | `main.cpp` 新建窗口失败撤回配置并提示；启动建窗全部/部分失败给出错误提示。 |
| **REV-27** | D80 拍板保持便携包+可选安装；`tools/install.ps1` 按目标 exe 筛进程、核对管道 PID、等待退出、同卷暂存校验并保留 `.previous` 备份。 |
| **REV-28** | `SingleInstance.cpp` 修正管道模式位、去掉降级、加消息边界/超时校验及仅允许当前用户 SID 的 DACL，并增单测验证（`app` 69/0）。 |
| **REV-29** | 清理 `LayoutEngine.h` 死常量与过期注释，`main.cpp` 的 `ApplySettingsChange` 改用 `SettingField` 强类型枚举分派。 |
| **REV-31** | `design/MacFolder-UI样板-v2.html` 滑块按帧合并，玻璃参数未变跳过重建。 |
| **REV-32** | 样板未换页/条目未变时复用网格、分页点与事件绑定，合并滚轮/resize、校验 `pos`、同步 D79 单页收行，自检通过。 |
| **REV-33** | `design/selftest-v2.ps1` 改由 Edge 自选调试端口并从独立配置目录读取 `DevToolsActivePort`，自检通过。 |
| **REV-34** | 全部源码、样板、文档与证据已拆分为 3 个本地提交（`3f64da0`、`0978fde`、`8b94db6`），工作区干净。 |

### Batch 7–8 新增修复（9 项，另计）

- **Batch 7**：资源管理器重启后恢复托盘图标，自动主题跟随系统实时刷新，自启动支持长路径并准确报告注册表错误，气泡校验像素尺寸且送图失败时隐藏，消除 C4458 后双构建 `/W4` 零警告。
- **Batch 8**：桌面网格查询失败后冷却 2 秒再重试，显示变化或资源管理器重启时清空两类缓存。F1–F24 严格校验数字。快捷方式逐字段清空缓冲区，路径仅接受 `S_OK`。图标缓存按进程和原子序号生成临时名，检查像素格式设置结果。

### Batch 9 边界修复

非文件拖入被拒后，`DragOver` 不再高亮或返回复制。JSON 将非有限数写为 `null`，严格校验数字格式和范围，并拒绝空输出指针。撤销备份路径兼容正反斜杠。新增的 3 条断言在旧实现上均失败，修复后全部通过。

### Batch 10 边界修复

拖入复制发布时显式处理无目录分隔符的路径，取消同步 I/O 后为每个未结束线程保留至少 250 ms 等待预算。托管目录兼容两种末尾分隔符，路径规范化失败时拒绝认定为托管副本。桌面抓取检查屏幕和内存 DC、位图及像素指针，并按需释放资源。后台抓取复用动画期降级逻辑，删除重复的 1.5 秒轮询。

### Batch 11 边界修复

DPI 换算对负坐标对称取整，零 DPI 按 96 处理。设备名与工作区统一按最近显示器查询。`Saturate` 拒绝无效尺寸、行距和非有限饱和度，颜色分量限幅后取整。`CompositionHost::Init` 失败时清理已建资源并向调用方返回错误，避免 `ready()` 误报。新增两条应用断言，旧实现 76/2，修复后 76/0。

### Batch 12 边界与文档修复（2026-12-29，关闭 `R261229-01..06`）

- **`R261229-01`（P2 · OLE 拖入效果协商）**：`OleDrop.cpp` 在 `DragEnter`/`DragOver`/`Drop` 与源端允许效果取交集（`sourceAllowed & AllowedEffectsForDropIn()`），仅允许 `COPY` 时接受；`MOVE`/`LINK`/`NONE` 均拒绝、清除高亮且不触发 `OnDropFiles`；`SimulateDrop` 支持默认 `DROPEFFECT_COPY` 掩码参数。`ProbeB5/DropCopy.cpp` 新增 2 条断言（`b5-test-drop` 74→76），旧实现 76/1，修复后 76/0。
- **`R261229-02`（P3 · JSON 有限浮点极值往返）**：`Json.cpp` 改用 C++20 `std::to_chars(..., general)`（回退 `%.17g`）替代 `%.10g`，确保 `double::max()`、`lowest()`、`1e300` 与高精度小数往返回读一致。`ProbeB6.cpp` 新增 1 条断言（`test-config` 77→78），旧实现 78/1，修复后 78/0。
- **`R261229-03`（P3 · 后台抓取代次保护）**：`DesktopBackdropService.cpp` 动画无缓存降级分支仅在 `myGen == gen_` 时清 `pending_`，避免清掉更新的待处理请求。
- **`R261229-04`（P3 · DComp 错误阶段诊断）**：`CompositionHost.cpp` 拆分 `CreateVisual(glassVisual)` 与 `AddVisual` 错误检查，保留准确失败阶段。
- **`R261229-05` / `R261229-06`（P3 · 验收清单对账）**：`B8-验收清单-20261130.md` 修正自动覆盖计数 10→11、注明 §2 历史快照口径，并将 A10 正常退出后托盘图标消失观察补入 B8 §3 与本文 REV-09。

### Batch 13 深度审计修复（2026-12-29，关闭 `B13-01..06`）

- **`B13-01`（P2 · 崩溃转储归属过滤）**：`CrashHandler.cpp` 的 `PruneOldDumps()` 仅计数并裁剪符合本程序命名格式（`MacFolder-YYYYMMDD-HHMMSS-p<PID>.dmp`）的文件，不再误删同目录其他程序的 `.dmp`；`ProbeCrash.cpp` 新增 2 条断言（`test-crashdump` 4→6）。
- **`B13-02`（P2 · 配置写入 1 MiB 上限对齐）**：`ConfigStore` 读写共用 `kMaxConfigBytes = 1u << 20`，`WriteFileAtomic()` 创建临时文件前拒绝超限写入并保留原文件；`ProbeB6.cpp` 新增 1 条断言（`test-config` 78→79）。
- **`B13-03`（P2 · 自启注册表与落盘事务回滚）**：`Autostart::ApplyWithPersist()` 统一处理只读降级保护、注册表预写失败拒提交及落盘失败按原始类型/字节快照无损恢复（不误删旧路径或带参自启命令），`main.cpp` 的 `ApplySettingsChange()` 接入该事务并在失败时提示气泡与返回 `false`；`ProbeSettings.cpp` 新增 4 条断言（`test-settings` 97→101）。
- **`B13-04`（P1 · 拖出面板接入 `StartDragOut`）**：`Messages.cpp` 的 `WM_MOUSEMOVE` 经 `HandoffInternalDragToDragOut()` 在越过拖动阈值且指针离开当前展开面板时结束内部拖动并经 `StartDragOutByIndex()` 按稳定 `itemId` 发起 OLE 拖出（支持跨页拖动且不干扰直接调用 `UpdateInternalDrag()` 的排序单测），返回后 `SyncCapture()` 恢复捕获；`ProbeB5/DropCopy.cpp` 新增 2 条断言。
- **`B13-05`（P1 · 拖动/点击稳定 `itemId` 校验）**：`InternalDrag` 记录稳定 `fromItemId`；松手单击与 `CommitInternalDrag()` 均核对/重解 `itemId`，防止期间 `Undo()` 改模型导致误启动或误排其他条目；`ProbeB5/DropCopy.cpp` 新增 2 条断言。
- **`B13-06`（P2 · 生长动画期排队点击需同页同项松手确认）**：`FolderWindow` 新增 `pendingLaunchReleased_`、`pendingLaunchPage_`、`pendingLaunchItemId_` 校验，终帧仅在已同格松手时兑现，按住跨越终帧后移开、翻页或 `Undo` 改模型均取消启动、同格同项松手仅启动一次；`ProbeWidget/InteractionAndFeedback.cpp` 新增 4 条断言（`test-widget` 335→339），`ProbeB5/DropCopy.cpp` 新增 1 条模型变化断言（`b5-test-drop` 76→81）。

### Batch 14 深度审计修复（2026-12-29，关闭 `B14-01..06`）

- **`B14-01`（P1 · 卸载清单化与防误删）**：`tools/uninstall.ps1` 校验 `MacFolder.exe` 为真实文件（`-PathType Leaf`）后仅删除 MacFolder 安装清单文件（`MacFolder.exe` / `.previous` / `LICENSE` / `README.md` / `uninstall.ps1`）及指向本目标的开始菜单快捷方式，仅在目录已空时移除目录本身，绝不递归删除目录内其他用户文件或子目录。
- **`B14-02`（P2 · 卸载目标进程与自启项隔离）**：`tools/uninstall.ps1` 按完整可执行路径筛选目标进程并经 `GetNamedPipeServerProcessId` 校验管道归属后再发 `quit`/停止，自启项（含 `MacFolder` 与 `MacFolder.Selftest`）同样校验路径匹配后再删；新增 `tools/recheck/test-uninstall.ps1` 5/5 通过。
- **`B14-03`（P2 · 本地 `.lnk` 网络目标/图标保护）**：`IconService.cpp` 解析 `.lnk` 后校验 `si.target` 与 `si.iconPath`，任一为网络路径时直接跳过同步属性查询与外壳提图，避免 UI 线程阻塞；`ProbeB6.cpp` 新增 2 条断言（`test-app` 76→78）。
- **`B14-04`（P2 · 设置窗 D2D 画刷创建失败兜底与有界重绘）**：`SettingsWindow.cpp` 检查 `CreateDCRenderTarget` / `CreateSolidColorBrush` / `BindDC` 返回值，失败时清理 `brush`/`rt` 并调度有界重绘定时器（`kPaintRetryTimerId`，最多重试 2 次），恢复后自动取消。
- **`B14-05`（P3 · 滑块标签不误入拖动与拖动仅预览）**：`SettingsWindow.cpp` 的 `BeginSliderDrag()` 校验轨道左界 `IsSliderTrackX`，避免点击左侧标签将小数四舍五入落盘，并修正 `WM_MOUSEMOVE` 为 `commit=false` 仅预览、松手提交一次。
- **`B14-06`（P3 · 重复录制相同热键退出录制态重绘）**：`SettingsWindow::CommitRecordedHotkey()` 在录制到相同热键且未落盘时仍调用 `Paint()` 退出“按键…/取消”界面；`ProbeSettings.cpp` 覆盖 B14-04/05/06 新增 3 条断言（`test-settings` 101→104）。

### UI 晶莹水晶玻璃与色彩解析优化（2026-12-29）

- **线性光色彩解析与零偏色**：`GlassShader.cpp` 引入 IEC 61966-2-1 sRGB↔线性光查找表（循环外预解码无背板基底，零每像素 `pow`），`GpuGlass.cpp` 背板纹理改 `R8G8B8A8_UNORM_SRGB` 硬件线性插值并修正色散通道序与 CPU 一致；去除 `FolderWindow/Backdrop.cpp` 重复饱和，统一 Rec.709 线性域单次柔和提鲜并移除 `chromaWeight` 彩度压扁与 `+(8,12,26)` 冷蓝偏色。
- **高通透水晶曲线与纯白光学高光**：亮部透射显著提升（输入 235 中心亮度 ~96 → 203，`<216` 保持白字描边高可读性；输入 160 中性灰 `rgb=(153,153,153)` 零色偏；暖琥珀保真），白纱/弧形反光/菲涅尔/镜面环全部改为纯净中性白；`PanelContainer.cpp` 展开态绘制玻璃贴图时不再铺不透明糊底，恢复 `glassOpacity` 真实桌面透射。`ProbeRender/Theme.cpp` 新增 4 条回归断言（`test-render` 233→237）。设计见 [2026-12-29-crystal-glass-design.md](superpowers/specs/2026-12-29-crystal-glass-design.md)。

### 苹果原生玻璃光影、微交互与弹窗磨砂玻璃统一（2026-12-29）

- **玻璃光影三项升级**：`Geometry.cpp::DrawOuterShadow` 升级为贴边超椭圆接触阴影 + 向下扩散柔和环境阴影（严格位于 10 DIP 外边距内不侵入主体）；`DesktopBackdrop.cpp` + `GlassShader.cpp` + `GpuGlass.cpp` 实现双尺度模糊透镜层次（中心柔化保可读、四周厚边折射带保留轻模糊壁纸纹理与棱镜色散，形变运动期自动退单尺度守住 120Hz 帧预算）；`GlassShader.cpp`/`GpuGlass.cpp`/`PanelContainer.cpp` 接入量化随动边缘镜面光向（`lightShiftDeg`，静态 0° 确定性）。
- **文件夹 UI 与微交互抛光**：`FolderWindow` 新增收敛即停表的轻量微交互通道（悬停渐入 `hoverAlpha`、按压 `0.94×` 轻缩与松手阻尼弹簧回弹、随指针微偏光向，静置与收起 0% CPU）；`ExpandedItems.cpp` 实现按压视觉缩放格内裁剪、分页点在 `expandProgress ∈ (0.72, 1.0]` 平滑淡入与活动微胶囊；`ResourceCache.cpp` + `CollapsedPreview.cpp` 落地收起态 3×3 异形图标非透明视觉包围盒归一化（上限 `1.35×`）与轻盈半透明 `9+` 胶囊；`FrameDispatch.cpp`/`CollapsedPreview.cpp` 柔化自适应字影。
- **设置弹窗与气泡磨砂玻璃统一**：`SettingsWindow.cpp` 升级为舒展 26 DIP 圆角半透明磨砂玻璃渐变、顶部光泽带、方向镜面亮边与柔和微投影控件；`BubbleAndText.cpp` 同步为半透明磨砂玻璃气泡与方向高光边。新增 9 条回归断言（`test-render` 237→244、`test-settings` 104→106），设计见 [2026-12-29-apple-native-glass-ui-design.md](superpowers/specs/2026-12-29-apple-native-glass-ui-design.md)。

### 2.2 2026-12-25 复核前已解决的历史项（简表留档）

| 原报告编号 / KI | 解决依据 |
|---|---|
| SEC-02/04、R6-01~07/09/10（KI-034~043） | `env-check.ps1` 严格错误与负向自证、`Start-Process` 路径加引号、`.gitignore` 排 `.dmp`、`CaptureService` 交付、菜单与 settings schema 单点化、拖出撤销三分语义、`580×492` 尺寸探针与 L1 桌面层验证均已闭环。 |
| 10-22 P1-1/P1-2/P2-1/P2-3、12-07 A-1/B-1/B-2/C-1（KI-169、KI-299~301） | 逐轴插值端点 ε 断言、空态虚线框自适应、Toggle 命中区收窄、启动后收起文案、玻璃强度提示、10 DIP 外投影留边、第 9 格 `9+` 角标均已修复。 |
| 排查 P1-4/5/6、P2-2、补充审计 X-01~07（KI-302~314） | 首启默认空态（仅 `--demo` 注入）、`--config`/配置损坏不写自启、设置落盘失败一律回滚、巨型 UI 文件拆分为子目录模块、拖动锚点基准、DPI 单链、`WM_CANCELMODE` 释放捕获、撤销防覆盖重试、剪贴板与 `WriteFileAtomic` 刷盘返回值校验、`test-crash` 事件同步均已落地。 |

### 2.3 复核确认不列为缺陷 / 已接受取舍

- **排查 P3-2**（`catch (...)` 与 `static bool`）：逐处核查均为单线程或合理兜底边界，无已证实缺陷。
- **代码审查 SEC-05 / SEC-07 / SEC-08**：离线 `file://` 样板无外联，SRI/CSP 与独立 profile 清理风险已评估接受。
- **10-22 P3-4**：弹簧按残差 ≤1px 判停（333–418ms）符合 D58 手感口径，非缺陷。

---

## 3. 维护规则

- 缺陷编号与历史复现过程保留在 [known-issues.md](known-issues.md) 及各带日期历史报告（顶部已标注历史快照导引）；本文只跟踪**当前未闭环项**。
- 新发现缺陷先验证再入 §1；核验通过后移入 §2，注明代码位置或门禁日志。
- 改完代码优先跑相关门禁；正式 300s A4 基准请在无其他 `MacFolder` 实例、桌面静置时运行。
