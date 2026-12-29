# MacFolder — Agent Guide

Win32 桌面文件夹（C++20 / MSVC / CMake+Ninja）。真相文档在 `README.md`、`docs/current-status.md`（当前唯一未决项与待验收清单）、`docs/decisions-v4.md`（增补 `docs/decisions-v3.md`）、`docs/README.md`、`docs/known-issues.md`、`docs/MacFolder-工作流程与批次计划-v8.md`；本文件只放 Agent 每次都要用到的入口。

## 新会话冷启动（优先按此顺序）

- 先读 `docs/current-status.md` 确认当前基线（截至 2026-12-29 Batch 4–14：Release/slim 双构建 `/W4` 零警告，已解决 28/34 项 REV 及 2026-12-29 Batch 12–14 共 18 项审计发现，当前剩余 6 项：0 项 P1、3 项 P2 实机/环境验收、1 项 P3 维护债、2 项 P3 暂缓/接受）；勿把 `docs/` 下带日期的历史审查报告或 `docs/MacFolder-优化清单-v2.md` 当作现行待办。
- 按任务再查 `docs/README.md` 对应契约（设计 v6 / UI v8+v9 / 批次计划 v8 / 决策 v4+v3）。桌面 `MacFolder-审查报告` 目录的 2026-10 旧报告已于 2026-12-29 清理，仅保留为未来外部只读审查归档目录。

## 构建与检查（优先用这些命令）

- 增量构建：`tools\build-b1.cmd Release` → 产物 `build\bin\MacFolder.exe`
- 瘦身构建（发布用，不含探针）：`tools\build-b1.cmd slim` → `build-slim\bin\MacFolder.exe`
- 双模式校验（确认 Release 含探针 / slim 拒绝探针）：`pwsh -NoProfile -File tools\recheck\check-build-modes.ps1`
- 一键检查：`pwsh -NoProfile -File tools\agent\check.ps1`（增量构建 + 冒烟门禁 `--test-config`、`--test-layout`；`-SkipBuild` 只跑门禁；`-Tests '--test-x'` 自定义）
- DSH 内等价入口：`verify_project` 工具（`repoRoot=C:\Users\19155\Desktop\MacFolder`，`mode=quick|full`，命令定义在 `.dsh/verify.json`）——改完代码、说“完成”之前调用它
- 基线回归（每批开工前）：`pwsh -NoProfile -File tools\regression.ps1 -Batch B1`
- 打包：`powershell -ExecutionPolicy Bypass -File tools\package.ps1`（只打 `build-slim\`，不要拿带探针的构建发布）

## 测试门禁

- 门禁是 exe 内建的 `--test-*` 开关（config / layout / widget / render / settings / undo / drop / launch / material / capture / crash / crashdump / app …），通过 = 退出码 0。展开/收起由 `--test-widget` 覆盖，当前未注册 `--test-expand`，误用会启动主程序。
- 只跑与改动相关的门禁；交付前至少一条相关门禁 + 构建通过。不要用 `--test-crash` 之类的破坏性探针当日常检查。
- 证据与复检脚本在 `tools/recheck/`、`docs/evidence/`；负向证明脚本（工装本身能报红）不可省略。

## 目录地图

- 窗口帧统计见 `ui/FolderWindow/FrameState.h` 和 `Diagnostics.cpp`，GDI 提交见 `Presentation.cpp`，命中见 `InteractionState.h` 和 `LayoutAndHitTest.cpp`。渲染缓存见 `ui/Renderer/ResourceCache.cpp`。渲染和拖放用例从 `ProbeRender/Cases.h`、`ProbeB5/Fixture.h` 定位。
- 先按职责和共用状态选择已有模块。新增文件应有独立职责，避免仅按行数拆分。历史证据先用 `./tools/agent/read-evidence.ps1 -List -Filter '*关键词*'` 查路径，去掉 `-List` 可还原到临时目录。

- `FolderWindow.cpp`、`Renderer.cpp`、`ProbeWidget.cpp` 用 find.ps1 的 `-File` 查同名子目录及关联模块。窗口、渲染器的独立实现见 `ui/FolderWindow/*.cpp`、`ui/Renderer/*.cpp`，共享私有声明见 `Internal.h`、`Impl.h`。探针帧节奏和拖动回归见 `probe/ProbeWidget{Pacing,Drag}.cpp`。渲染单帧状态见 `ui/Renderer/PaintPass.h`，探针共享窗口、报告和尺寸见 `probe/ProbeWidget/Cases.h`。探针执行顺序在 `ProbeWidget.cpp`。旧复检若按原文件文本注入，先用 `$copy = ./tools/agent/legacy-copy.ps1`，在输出的临时副本里运行对应脚本。

- 快速定位（PowerShell 7）：`./tools/agent/find.ps1 WM_MOUSEMOVE` 分组返回源码签名或消息分支、探针引用、KI 摘要，每组默认 5 条。可换成 `KI-308`、`RunTestUndo` 等字面量。签名为启发式匹配，查调用或漏项加 `-AllLines`。
- 文件内导航用 `./tools/agent/find.ps1 -File FolderWindow.cpp -Limit 12`，可追加关键词。无参数列探针实现，加 `-Limit 50` 展开。开关映射查 `src/probe/ProbeDispatch.cpp`。
- 拖放与撤销从 `ui/FolderWindowB5.cpp` → `b5/` → `ProbeB5.cpp` 定位，配置与应用探针在 `ProbeB6.cpp`，启动探针在 `ProbeShellServices.cpp`。

- `src/ui/` 窗口与渲染（`FolderWindow.*`）· `src/config/` 配置 · `src/app/` 应用层 · `src/b5/` 拖放 · `src/probe/` 探针 · `src/main.cpp` 入口
- `tools/` 构建/回归/证据脚本 · `tools/agent/` Agent 检查入口 · `docs/` 设计与验收 · `build/`、`build-slim/`、`dist/` 是生成物，不手改

## 硬约束（详见 README）

1. 不向桌面或他人窗口注入真实鼠标/键盘（不用 SetInput/mouse_event/SetCursorPos/全局钩子）
2. 不动他人窗口（不 SetWindowPos 他人窗口、不 hook 其他进程）
3. 未经同意不写自启动、不改系统设置
4. 不复制 GPL / 无许可证代码
5. 批处理 `.cmd` 保持 ASCII + CRLF；不要用 `if errorlevel N`（用捕获后的 `%errorlevel%` 字符串比较）
6. 不熟悉的模块先读 `docs/known-issues.md` 对应 KI 再动手；工作区里可能同时有其他人的未提交改动，只提交自己的文件

## 上下文 / Token 预算与审计收敛（2026-12-21 反思后硬规则）

> 起因：2026-12-20 补充审计整读了超长文档与大量源码、并行 4 个子代理全因配额失败、试错返工多，最终只产出 7 条发现且信号占比低。以下规则优先于“多读一点以防万一”。

1. **文档先检索后精读**：`known-issues.md`、`README.md`、报告类文件禁止一上来整本读。先 `Select-String`/`grep` 标题、KI 编号、关键词，再只读命中附近区间；单次整读超过约 500 行须先说明必要性；除完成任务后的必要自检回读外，不重复读已读内容。
2. **源码先定位后读函数**：先看 `git diff --stat` / 最近改动，再用符号或关键词定位，只读目标函数及相邻区间；不要连续整读 `FolderWindow.cpp`、`Renderer.cpp`、`Probe*.cpp` 等大文件。审计优先最近改动与小型高风险模块；**同时保留的未决候选最多 3 个，验证完一个可补入下一个**，不是给整轮发现总数设上限。
3. **子代理先试点**：先用 1 个窄范围子代理确认配额可用，未确认前不并发派 4 个。子代理运行期间不重复读同一范围；遇到 `ACCOUNT_QUOTA` 等失败不原样重试，改为自己定向读或收尾。
4. **工具输出限流**：命令默认 `Select-Object -Last N` / `--stat` / 只打印摘要，但必须保留关键首错/失败行，不可把首错截掉；`git diff` 只给目标文件或目标 hunk；日志与构建输出写 `%TEMP%` 后只回读汇总与失败行；不要把整份门禁日志或长 diff 灌进上下文。
5. **验证按范围分级**：先跑与改动直接相关的 1–2 支门禁 + 新断言；需要时做一次负向证明（旧代码/破坏态即可）；全量 `run-gate` 不在每次小改后反复跑，只在收尾/里程碑跑一次（优先后台）；若全量红项确由本次改动引起，修复后先重跑相关门禁，收尾再跑一次全量（同一轮最多 2 次）。遇到既有的无关环境抖动（如高负载下 D54 抖动率偶发超 3%、KI-187 偶发红；`glass-snapshot` 已在 REV-02 修复）记录一次即可，不顺手扩大排查。
6. **试错一次设计好**：临时夹具/构建脚本先检查编译模式、退出清理、边界夹取（如屏幕右缘、日志文件占用）；同类错误不重复。夹具产物放 `%TEMP%`，只把证据日志与报告纳入提交。
7. **预算检查点（软目标，不是精确计时）**：定向阅读/侦察约 25%，候选审计与验证约 50%，报告/提交/自检约 25%。若工具输出或上下文明显超预算、或上下文过半仍无已证实候选，立即停止扩面，交付“已证实发现 + 未覆盖范围”，不要用更多阅读补安全感。
8. **范围不漂移**：用户说“只修第一部分”就只改那部分，不顺手修未要求的其他发现或重写历史文档。报告写结论、证据、未做项，不复述整份已知问题；内部推理按“最多 3 个同时未决假设、短链条”收敛。
