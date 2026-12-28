# MacFolder 排查与清理报告（2026-12-20）

> **状态导引（2026-12-25 复核）**：§1–§2 是 2026-12-20 清理轮的历史记录（仍有效）；§3 的 30 条状态与行号仅对应当时工作区，后续多轮修复与重构已改变多项结论。当前复核已确认 P1-4/5/6、P2-2 等解决，另有多项部分解决、范围缩小或降级；30 条的现行状态与最新行号全部以 [当前审查报告与状态](current-status.md) 为准（映射见其 §5）。配套《文件状态记录》§B 的“0 修复/29 未修”同为 12-20 时点快照，不再代表现状。

> 范围：`C:/Users/19155/Desktop/MacFolder` 全目录（源码、工具、文档、构建/发布产物、隔离区、隐藏目录）。
> 方法：只读排查 + 仅删除 `.gitignore` 已覆盖的未跟踪垃圾；新增本报告与状态记录并同步 `docs/README.md` 索引。**未改任何既有源码/测试/契约文档正文，未重新构建，未跑门禁**。
> 配套状态记录：[MacFolder-文件状态记录-20261220.md](MacFolder-文件状态记录-20261220.md)（本报告中的 C/M/K/U 编号与之一一对应）。

## 0. 摘要

- 清理 4 项，释放 **4,263 个文件 / 396,570,269 字节（378.19 MiB）**：
  - 旧隔离区 `_trash-20261027/`（350.16 MiB，含已撤回的 WinUI3 实验构建与旧探针输出）
  - 旧隔离区 `_trash-20261103/`（7.69 MiB，可重跑门禁再生的报告/PNG）
  - 临时验证构建目录 `build-verify/`（20.34 MiB）
  - 被 `.gitignore` 明确标为"不归档、已取代"的过期日志 `docs/evidence/B7a2C-gates-20261022-1319.log`（847 字节）
- 保留：全部源码/配置/依赖/文档/活动构建 `build`、`build-slim`、发布产物 `dist`、`.git`、`.workbuddy` 项目记忆、以及 12-07/12-10 尚未提交的审计交付物。
- 待确认：`.designkit-history-delivery/`（12 KB，设计工具会话记录，非项目内容但未确认工具是否依赖，未删）。
- 既有 30 条排查问题：本报告出具时 **0 条已修复**、1 条部分缓解（P1-3 仓库膨胀，本次清理释放 378.19 MiB 未跟踪垃圾；被跟踪的 `docs/evidence` 未动）、其余 29 条登记待排期。
  **同日收口（2026-12-20 下午，详见 [known-issues §106](known-issues.md)）**：**P1-4 / P1-5 / P1-6 / P1-7 已修复**（KI-302~KI-305），门禁 12 支 **964 项 ALL GREEN**；另附带修掉一个工具链阻塞（KI-306，MSVC 14.52 下工程编不过）。P1-1 / P1-2 未做，P1-3 仍为部分缓解。
- 计数校正：上一轮回答的汇总行写"P1×6 / P2×14 / P3×6"，与逐条编号不符；实际为 **P1×7 / P2×18 / P3×5 = 30 条**，本报告与状态记录均按实际逐条编号列出。

---

## 1. 本次清理（文件状态 = 已清理）

| 编号 | 路径 | 清理前规模 | 判定依据（为什么"明确无用"） | 处理 | 当前结果 |
|---|---|---|---:|---|---|
| C-01 | `_trash-20261027/` | 3,912 文件 / 367,172,715 B（350.16 MiB） | 2026-10-27 整理轮移入的隔离区：`winui3-build/`（D75 已撤回的 WinUI3 实验构建，243 MiB）+ `probe-out/`（117 MiB 可重生探针输出）；`.gitignore` 的 `/_trash-*/` 明确不属于仓库 | 整目录删除 | 已删除，目录不存在 |
| C-02 | `_trash-20261103/` | 263 文件 / 8,064,498 B（7.69 MiB） | 2026-11-03 隔离区：`*-out/` 门禁输出与 3 个 `build-analyze-*.log`；自带 README 注明"可重生成、确认后 `rm -rf`"，无一被 `git ls-files` 跟踪 | 整目录删除 | 已删除，目录不存在 |
| C-03 | `build-verify/` | 87 文件 / 21,332,209 B（20.34 MiB） | 2026-12-11 审计验证副本（`MF_BUILD_DIR=build-verify`）；`run-gate.ps1` 只认 `build/`，`package.ps1` 只认 `build-slim/`，仅两份审计记录提及、可重建 | 整目录删除 | 已删除，目录不存在 |
| C-04 | `docs/evidence/B7a2C-gates-20261022-1319.log` | 1 文件 / 847 B | `.gitignore` 明示"一轮早已被取代的门禁日志（不归档）"；`git ls-files` 为空（未跟踪） | 删除单文件 | 已删除 |

合计：**4,263 文件 / 396,570,269 字节（378.19 MiB）**。删除前确认无运行中的 `MacFolder.exe` 进程；除按索引规则同步 `docs/README.md`（M-03）外，源码、配置、依赖与被跟踪文档正文均未触碰（`git status` 仅保留清理前已有的 21 个修改 + 未跟踪审计交付物，另新增 M-01/M-02/M-03/M-04）。

## 2. 保留与待确认（文件状态 = 保留 / 待确认，详见状态记录 §A）

- **保留（K 系）**：`src/`、`assets/`、`third_party/`、`CMakeLists.txt`、`LICENSE`、`.gitignore`、`.gitattributes`、`README.md`、`tools/`、`design/`、`docs/`（含 `docs/evidence/` 被跟踪证据）；活动构建 `build/`（20.33 MB，`run-gate.ps1` 依赖）与 `build-slim/`（10.27 MB，`package.ps1` 依赖，发布瘦身构建）；发布产物 `dist/`（1.11 MB，`MacFolder-0.1.0.0-win64` 与 zip）；`.git/`、`.workbuddy/`（项目记忆，系统约束禁止删除）；未跟踪但属现行交付的审计文档/证据/工具（`docs/MacFolder-UI观感审计-20261207.md`、`docs/evidence/AUDIT-ui-20261207/`、`docs/evidence/UI-fix-20261210/`、`tools/audit-{pixels,measure,measure2}.py`）及既有的 21 个未提交改动文件（除 `docs/README.md` 按索引规则同步外均未动）。
- **待确认（U 系）**：`_trash` 已按用户"清理明确无用临时文件"指令删除；仅 `.designkit-history-delivery/`（2 个 JSON、12 KB）保留待确认——`.gitignore` 注明它是 designkit 工具会话状态而非项目内容，但属外部工具自有数据，是否删除由用户决定。

---

## 3. 前述排查发现与当前结果（30 条）

> 状态口径：未修复 = 仅登记/建议，本轮未改代码；部分缓解 = 清理动作带来有限改善，根因未除。涉及行号以当前工作区（含 21 个未提交改动）为准。

### 3.1 整体架构

- **P1-1 生产类与测试夹具深度混编** — 问题：`MF_WITH_PROBES` 默认 `ON`，`src/probe/` 约 1.6 万行（源码约 40%）与产品同 exe；`FolderWindow.h` 有 78 处 `*ForTest` 钩子及测试开关字段；发布仅靠 `package.ps1` 事后探测拒绝。涉及：`CMakeLists.txt:39`、`src/probe/*`、`src/ui/FolderWindow.h`、`tools/package.ps1`。处理措施：不改代码，登记待排期（建议默认 OFF + 门禁独立 target + 钩子收进接口）。当前结果：**未修复**。
- **P1-2 退役/实验双轨代码仍编进产品** — 问题：DDA `CaptureService` 仍在 `RunApp` 启动线程但 D77 后无订阅；`StartBackdropCapture` 保留 early-return 与"删 return 即恢复"提示，`StartBackdropCaptureLegacy`/`FollowBackdrop` 无产品调用点，`--dcomp` 整套 GPU 玻璃路径休眠。涉及：`src/main.cpp:854`、`src/ui/FolderWindow.cpp:930-1017`、`src/capture/CaptureService.*`、`src/ui/GpuGlass.*`、`CompositionHost.*`。处理措施：不改代码，建议标 DEPRECATED 或拆实验分支。当前结果：**未修复**。
- **P2-1 `main.cpp` 上帝模块与全局 `g_app`** — 问题：配置、自启、托盘、热键、管道、模态框、控件工厂均在一处；管道线程无同步读 `g_app->trayWnd`。涉及：`src/main.cpp:66-85,114-180,776-973,932-937`。处理措施：建议拆 `AppController`/`CommandRouter`/`WidgetFactory`。当前结果：**未修复**。
- **P2-2 UI 类与函数过长** — 问题：`FolderWindow.cpp` 3,428 行 + `FolderWindowB5.cpp` 1,104 行；`Renderer.cpp` 3,160 行，`RenderPass` 约 1,900 行。涉及：`src/ui/FolderWindow.{h,cpp}`、`FolderWindowB5.cpp`、`Renderer.cpp:1193-3117`。处理措施：建议按动画/背板/拖放/菜单拆分。当前结果：**未修复**。

### 3.2 目录结构

- **P1-3 仓库与文档膨胀** — 问题：`docs/` 被跟踪 1,296 文件（885 PNG + 542 log，约 31 MB），`.git` 约 60 MB；工作区残留 `_trash-*` 与验证构建；README 61 KB 且堆叠历史快照。涉及：`docs/evidence/`、`README.md`、`.git/`。处理措施：本轮删除 4 项未跟踪垃圾（378.19 MiB）；`docs/evidence` 为被跟踪证据未动；建议后续按批次归档/去重证据、精简 README。当前结果：**部分缓解（仅未跟踪部分；跟踪证据仍大）**。
- **P2-3 目录按批次命名与 glob 收源** — 问题：`src/b5` 以批次号命名（领域上应为 items/model）；`src/probe` 混在 `src/`；`tools/no-probes/NoProbeDispatch.cpp` 因 CMake glob 需特判置于 `src` 外。涉及：`src/b5/`、`src/probe/`、`CMakeLists.txt:29-51`。处理措施：建议按层重组并显式列源文件。当前结果：**未修复**。

### 3.3 模块职责与依赖关系

- **P2-4 "依赖单向"与实际不符** — 问题：`ui/FolderWindow.h` 直接 include `b5/*`（4 条）与 `config/ConfigStore.h`（2 条），并持有 `b5::UndoStack`、`model_`、`DropTarget*`。涉及：`src/ui/FolderWindow.h`、`src/b5/*`、`src/config/*`。处理措施：建议把模型/撤销/拖放收进 `FolderModel` 服务。当前结果：**未修复**。
- **P2-5 多处双实现/多源真相** — 问题：两套背景链（DDA vs 宿主快照）；`SettingsWindow` 与 `Renderer` 各自建 D2D/DWrite；托盘与管道各写一遍命令分派；`ShowAbout` 硬编码 `0.1.0` 与 `MacFolder.rc` 版本双源。涉及：`src/main.cpp:172,687-745`、`src/ui/SettingsWindow.cpp`、`src/capture/CaptureService.*`、`src/ui/DesktopBackdropService.*`。处理措施：建议统一命令分派、版本号单一来源。当前结果：**未修复**。

### 3.4 业务流程

- **P1-4 首次启动默认内容为测试夹具** — 问题：主文件夹 `hasItems=false` 时使用内置 9 条演示项，第 9 条为故意失效的 `坏条目（不存在）→ C:\no\such\target.exe`。涉及：`src/main.cpp:378-397`。处理措施：建议产品默认空文件夹，演示项移入探针/`--demo`。当前结果：**已修复（2026-12-20，KI-304）** —— 产品默认空文件夹，演示项收进 `--demo` 开关；实机验证两条日志路径。
- **P1-5 `--config`/配置损坏时仍改写用户自启注册表** — 问题：`RunApp` 无条件 `ApplyAutostart`；自定义配置或配置损坏回落默认时 `autostart=false`，若用户真实 HKCU Run 已启用会被删除。涉及：`src/main.cpp:559-574,797-804,807-819`、`src/app/Autostart.cpp`。处理措施：建议 `--config`/configBroken 时禁止注册表副作用。当前结果：**已修复（2026-12-20，KI-302）** —— 两条路径一律不触碰 HKCU Run；实机验证：伪造已启用的自启项后跑 `--config` 夹具，值仍在，随后还原注册表。
- **P2-6 热键冲突时旧键丢失且不回滚** — 问题：`ReRegisterHotkey` 先注销旧键再注册新键，新键被占用时旧键不会恢复。涉及：`src/main.cpp:604-611,619-623`。处理措施：建议注册失败时恢复旧键。当前结果：**未修复**。
- **P2-7 设置面板 `WA_INACTIVE` 自动隐藏的激活回滚风险** — 问题：`ShowAt` 用 `SetForegroundWindow+SetFocus`，`WM_ACTIVATE(WA_INACTIVE)` 直接 `Hide()`，后台触发时可能"打开即消失"。涉及：`src/ui/SettingsWindow.cpp:339-359,1113-1117`。处理措施：建议校验前台/走捕获路径。当前结果：**未修复**。
- **P2-8 拖入并发失败无用户反馈** — 问题：每次拖入新起线程并发枚举 owned 目录，`CopyFileW(bFailIfExists=TRUE)` 第二个失败；`PumpDropCompletions` 对空结果只记日志并删占位，不弹气泡。涉及：`src/ui/FolderWindowB5.cpp:249-265,294-345`。处理措施：建议每窗口串行复制队列 + 失败 toast。当前结果：**未修复**。
- **P2-9 撤销备份崩溃后成孤儿** — 问题：`.b5bak-*` 隐藏备份只在 `Destroy` 清理，崩溃遗留无启动清扫；撤销栈仅内存。涉及：`src/ui/FolderWindowB5.cpp:523-536`、`src/ui/FolderWindow.cpp:375-380`。处理措施：建议启动时清理 owned 目录孤儿备份。当前结果：**未修复**。

### 3.5 接口与数据设计

- **P1-6 写盘失败仍报"已生效并落盘"** — 问题：`ApplySettingsChange` 丢弃 `Persist()` 返回值并无条件记录"已生效并落盘"；只读态/磁盘失败时用户误以为已保存。涉及：`src/main.cpp:114-126,615-655`、`src/ui/SettingsWindow.cpp`。处理措施：建议返回并展示失败、面板标示只读态。当前结果：**已修复（2026-12-20，KI-303）** —— 落盘失败时记 Error + 托盘气泡，且跳过注册表/热键等外部副作用。⚠ 失败分支**未实机验证**（需构造只读配置或磁盘满），只做了代码路径核对。
- **P2-10 配置字段冗余与"写而不读"** — 问题：`coexistWarn`/`portable`/`onboardingDone` 无消费方，`onboardingDone` 无 RowId 也无标注；`FolderConfig.name` 与 `label` 双写；`sourceMode`/`sourcePath` 产品未用；`positions` 线性查找 + `lastMonitor` 冗余。涉及：`src/config/ConfigStore.h`、`src/ui/SettingsWindow.{h,cpp}`、`src/main.cpp`。处理措施：建议标注 dormant 并在 schema 升级时收口。当前结果：**未修复**。
- **P2-11 配置临时文件名硬编码与 `MAX_PATH` 截断** — 问题：`WriteFileAtomic` 固定生成 `folders.json.tmp.<pid>`，`--config` 其他文件名时临时名/清理 glob 仍按 `folders.json.tmp.*`；`_snwprintf_s(_TRUNCATE)` 长路径静默截断。涉及：`src/config/ConfigStore.cpp:469-486,746-800`。处理措施：建议临时名派生自目标文件名、路径改用 `std::wstring`。当前结果：**未修复**。
- **P3-1 单实例管道无鉴权** — 问题：裸 UTF-16 文本、无调用方校验；第二实例固定发 `show` 忽略参数。涉及：`src/app/SingleInstance.cpp:50-112,150-170`、`src/main.cpp:781-784`。处理措施：建议校验调用方 PID、加长度头。当前结果：**未修复**。

### 3.6 代码质量

- **P2-12 跨文件常量靠手工同步与字符串字段名** — 问题：`LayoutEngine` 与 `Renderer` 的标签字号/行高常量注释要求"改一处同步两处"；`ApplySettingsChange` 按裸字符串匹配字段。涉及：`src/ui/LayoutEngine.h:224-225,251`、`src/ui/Renderer.h:383,429`、`src/main.cpp:615-655`。处理措施：建议抽共享 `UiTokens.h` 与 `enum class SettingField`。当前结果：**未修复**。
- **P2-13 注释体量过大且部分过期** — 问题：整行注释 8,425 / 40,322 行（21%）；`ConfigStore.h:40` 仍写"9 字段"（实际 12）、`SettingsWindow.h:76` 仍写"9 行"（实际 12）、`SettingsWindow.h:10` 仍标"theme（待 B7b）"。涉及：`src/config/ConfigStore.h`、`src/ui/SettingsWindow.h` 及全库。处理措施：建议决策历史回 `docs/adr`、过期注释即改。当前结果：**未修复**。
- **P3-2 局部健壮性** — 问题：4 处 `catch (...)` 吞异常；`static bool warned/registered` 非原子存在潜在数据竞争。涉及：`src/b5/ItemModel.cpp:115`、`src/common/Json.cpp:243`、`src/ui/DesktopBackdropService.cpp:57`、`src/ui/FolderWindowB5.cpp:261`、`src/app/SingleInstance.cpp:38`、`src/main.cpp:266`、`src/ui/FolderWindow.cpp:2343`。处理措施：建议改 `std::atomic` 或写明单线程约束。当前结果：**未修复**。

### 3.7 错误处理

- **P2-14 日志同步刷盘且持全局锁** — 问题：`Log::Write` 全程持 `g_mu`，重定向 stdout 每行 `FlushFileBuffers`、文件日志每行 `fflush`，UI/抓帧/快照线程共用。涉及：`src/common/Log.cpp:77-116`。处理措施：建议异步日志线程 + 批量刷盘。当前结果：**未修复**。
- **P3-3 关键失败只写日志** — 问题：控件创建、拖放注册、落盘、拖入复制失败均只记日志，用户侧表现为"少窗口/点了没反应/条目消失"。涉及：`src/main.cpp:500-503,841-843`、`src/ui/FolderWindowB5.cpp:329-334`。处理措施：建议统一为可见提示。当前结果：**未修复**。
- **P3-4 日志含本地路径明文** — 问题：拖入/启动/落盘日志含完整用户路径，本地保留 7 天/24 MB，无脱敏开关。涉及：`src/common/Log.cpp:118-162`、`src/ui/FolderWindowB5.cpp`。处理措施：建议加脱敏选项。当前结果：**未修复**。

### 3.8 测试覆盖

- **P1-7 无 CI，门禁绑定真实桌面且计数手工同步已漂移** — 问题：12 支门禁依赖本机 DPI/桌面图标/壁纸/窗口；`Expect` 手写在 `run-gate.ps1`；README 写 956 项 / app 65，脚本实际 `Expect=69`、合计 960。涉及：`tools/recheck/run-gate.ps1:60-92`、`README.md:7`。处理措施：建议纯函数层接入无头 CI、计数由报告生成；README 与脚本对齐待排期。当前结果：**计数部分已修复（2026-12-20，KI-305）** —— 实测漂移是**三处**而非两处（12-10 的 §105 给 `--test-settings` 加了 4 条断言却没同步 `Expect=77`）；已改 `Expect=81`、README 改 **964 项**（`app 65→69`、`settings 77→81`），全量门禁复跑 **964 ALL GREEN**。⚠ "无 CI / 门禁绑定真实桌面"**未解决**；另登记 KI-307（`test-crash` 的 A5「真的写过」在连跑负载下抖动，9/16 报红、单跑 13~15/16 全绿）。
- **P2-15 测试覆盖分布不均** — 问题：渲染/布局/控件覆盖厚，`common/` 无独立单测，`shell/` 仅手跑 `probe-*` 不在 12 支门禁，`--dcomp`/GPU 玻璃不在门禁。涉及：`src/common/*`、`src/shell/*`、`src/probe/ProbeShellServices.cpp`、`tools/recheck/run-gate.ps1`。处理措施：建议补 common/shell 纯逻辑单测并纳入统一 runner。当前结果：**未修复**。
- **P2-16 工作区存在未提交改动** — 问题：21 个已修改文件 + 6 个未跟踪项，门禁结论无法绑定到提交。涉及：`git status`（见状态记录 §A）。处理措施：本次不替用户提交；新增本报告/状态记录并同步 `docs/README.md`，建议按主题拆分提交。当前结果：**未处理（未提交）**。

### 3.9 配置与部署

- **P2-17 安装脚本固定等待与发布配套缺失** — 问题：`install.ps1` 发 `quit` 后固定等 800 ms 即覆盖 exe；无代码签名、无"应用和功能"卸载项、无升级/回滚。涉及：`tools/install.ps1`、`tools/uninstall.ps1`、`tools/package.ps1`。处理措施：建议轮询进程退出、补卸载注册项/签名。当前结果：**未修复**。
- **P2-18 默认构建带探针** — 问题：`MF_WITH_PROBES=ON` 默认产出 1.6 MB 探针版；`file(GLOB_RECURSE)` 隐式收源。涉及：`CMakeLists.txt:29-51`。处理措施：建议 `CMakePresets.json` 区分 dev/release 并显式列源。当前结果：**未修复**。
- **P3-5 数据根回退路径不稳定** — 问题：取不到 `APPDATA` 回退 `.\MacFolder` 随工作目录漂移；`settings.portable` 只写不读。涉及：`src/config/ConfigStore.cpp:19-34`、`src/config/ConfigStore.h:83`。处理措施：建议回退 `%LOCALAPPDATA%` 或明确报错；portable 收口。当前结果：**未修复**。

---

## 4. 一致性核对

| 维度 | 数量 | 与状态记录对照 |
|---|---:|---|
| 已清理条目（C-01…C-04） | 4 项（4,263 文件 / 396,570,269 B） | 状态记录 §A 已清理 4 行，逐一一致 |
| 已修改/新增（M-01…M-04） | 4 项 | §A 已修改 4 行一致（含 `.workbuddy` 记忆日志） |
| 保留（K 系） | 覆盖源码/配置/依赖/文档/活动构建/发布产物/审计交付/未提交改动 | §A 保留清单一致 |
| 待确认（U 系） | 1 项 `.designkit-history-delivery/` | §A 待确认一致 |
| 排查问题 P1 / P2 / P3 | 7 / 18 / 5 = 30 | §B 逐条列出 30 行；**同日收口后**：P1-4/5/6/7 已修复（KI-302~305）、P1-3 部分缓解、P1-1/P1-2 未做，P2/P3 全部未动 |

未验证项：本次未重编、未跑门禁、未核验 `--dcomp` 休眠路径细节；30 条问题的行号来自清理前只读核对，清理未触碰 `src/`/`tools/`/`docs/` 既有文件，行号仍成立。

## 5. 后续优先行动（沿用上轮结论；①② 已于 2026-12-20 下午完成）

1. ~~修 P1-5（`--config`/configBroken 禁止改写 HKCU Run）与 P1-6（落盘失败如实反馈）~~ —— **已修**（KI-302 / KI-303）。
2. ~~修 P1-4（首启默认空文件夹，演示项移入探针）~~ —— **已修**（KI-304）；**P1-1（`MF_WITH_PROBES` 默认 OFF）未做**，须先有 dev/release 预设。
3. ~~对齐 README 与 `run-gate.ps1` 计数~~ —— **已对齐**（KI-305：956→964、app 65→69、settings 77→81）；提交 P2-16 的未提交改动仍待用户处理。
4. 评估 `docs/evidence` 去重归档与 P1-2 退役双轨代码清理；确认 `U-01` 是否删除。
5. **新增待拍板**：KI-307 —— `test-crash` 的 A5「多数轮次真的写过」在连跑 12 支门禁时抖动（9/16 报红，单跑 13~15/16 全绿），是否放宽 400ms 宽限。
