# MacFolder 当前审查报告与状态（2026-12-28）

## 12 月 28 日更新

[D78、D79、D80](decisions-v4.md) 已落地。A4 按私有工作集验收并另报总工作集，单页网格收掉末尾空行，多页保留固定容量，发布支持便携包与可选安装。下方 12 月 26 日的工作集和网格待决项已解决。

- `bench.ps1` 补充采样失败诊断，每次重试清空旧样本，CIM 瞬时错误可重试。展开窗口在同一 UI 线程共享 1500 ms 进程快照。
- REV-06 增加 180 ms 失焦保护，鼠标点击外部仍可关闭。`run-gate.ps1` 将设置门禁期望数从 95 调至 97。REV-11 缩短日志锁持有时间，REV-29 使用 `SettingField` 枚举分派并保留原文案。

| 构建 | SHA-256 | 模式校验 |
|---|---|---|
| Release | `84728C947768D8AECBE6DFD1288D5BFC9B2A59DB61643EE85509E5304A4D5F42` | 含探针，退出 0 |
| slim | `DD87491FF89C66FCDC63BC21EC21AF613CDACEEEC8601F4C0171A76852414FBA` | 拒绝探针，按预期退出 2 |

双构建及模式校验脚本均退出 0。[rev28 门禁](evidence/ANIM-scale-gate-rev28-20261228-1908.log) 10 支正例 775 项全过，玻璃负例按预期 4 项中失败 1 项。Widget 单跑一次，335 项全过，含 D54。合计 **1110 项正例全部通过**。未跑崩溃和转储探针。

slim 15 秒冒烟测得收起态私有工作集峰值 14.816 MiB、CPU 0.0000%，展开态 22.555 MiB、CPU 0.4142%。展开态较上轮 0.725% 低 0.3108 个百分点，本次低于 0.5% 目标，仍需静置完成正式 300 秒 A4 基准。

待人工验证的场景包括双屏与高 DPI、真实热键冲突、拔盘与断网、Win+D、UAC。

## 12 月 26 日第二轮更新

本节覆盖下方同编号的旧状态。Release 和 slim 均已构建。九支正例从 995 增至 **1000 项，全部通过**。玻璃破坏组只有 GS-03 失败。[门禁日志](evidence/ANIM-scale-gate-rev26c-20261226-1257.log)记录该次构建。之后仅调整了 C++ 截图夹具的第四个图标和最少图标数断言，重新构建并跑了配置、布局、启动、截图、玻璃正负例。[补测记录](evidence/REV-followup-20261226.log)含最终文件哈希及单项结果。未跑强杀、崩溃转储或完整发布门禁。

### 需要决定的产品行为与验收标准

| 项目 | 可选方案 | 建议 |
|---|---|---|
| REV-09 / KI-198 工作集 | 保留三窗 40 MiB 总工作集上限，或改为三窗 40 MiB 私有工作集并继续报告总工作集 | 建议后者。需另测私有工作集，目前只采集到总工作集与私有字节，两者都不能替代私有工作集。决定前按原标准记录超标。 |
| REV-22 网格 | 保留固定容量，或单页不足时收缩空行、多页固定 | 建议单页收缩，多页保持稳定。将影响展开尺寸、锚点和动效，当前保留原行为。 |
| REV-27 发布范围 | 继续提供便携包和可选安装，或增加 Windows 应用列表登记与代码签名 | 建议当前保持便携包。未写注册表或使用签名身份。 |

### 已修复和已验证的范围

| REV | 第二轮结果 |
|---|---|
| 03 | 复现当前壁纸下浅色主题对比度偏低。名称和空态改用四向短描边，空态提高不透明度。详见下表。 |
| 09 | 同一 UI 线程 250 ms 内复用进程列表，避免多个窗口重复逐进程查询。三窗各 30 项，预热 4 秒、各采样 10 秒。按一个逻辑核计，[调整前](evidence/REV09-usage-20261226-125347.log)展开 CPU 0.62%，[调整后](evidence/REV09-usage-20261226-125512.log)为 0.46%，收起 0%。收起与展开工作集峰值 40.55 / 54.64 MiB。启动至消息循环含轮询开销为 264 / 290 ms。各一次，测于文字描边修改前，不能据此承诺最终发布性能。 |
| 12–13 | 窗口测试入口、菜单注入和形变测试状态按 MF_WITH_PROBES 隔离，保留产品需要的动画控制和运行中条目统计。关于窗口从可执行文件版本资源取版本，使用实际数据目录。 |
| 17 | 收起动画用实际进度和两端行程限制相邻帧中心位移，允许 4 px 取整误差。剪贴板分配、清空失败各增一条，原先已有写入失败断言。修正分配前就清空原内容的问题。配置刷盘和关闭失败注入各增一条，断言原文件、备份、临时文件。测得 widget 332、undo 62、config 75。截图夹具解析到四个预览图标，收起和遮挡两图生成，旧桌面层与托盘不可见两图跳过。独立启动 3/3 并确认退出。 |
| 26 | 全部窗口失败或无法确定数据目录时给出错误提示，部分失败时给出失败数。未人为破坏用户环境验证。 |
| 27 | 安装按目标 exe 路径筛选进程，核对管道所属 PID 后才发退出。暂存校验后替换并保留 MacFolder.exe.previous。在临时目录用 Windows PowerShell 禁止启动与快捷方式，首次安装通过，锁定目标时退出 1 且旧文件不变，解锁后升级成功，备份内容和 slim 哈希一致，临时文件数为零。未在实际安装目录演练。仅对 exe 提供备份。 |
| 28 | 命名管道通过 DACL 仅允许本机当前用户 SID，验证 DACL 与同账户客户端连接。相同账户的其他程序仍可调用命令，未把这一权限描述为应用身份验证。 |
| 29 | 移除剩余三项无引用布局常量，纠正设置条目及主题消费注释。字符串分派仍属维护项。 |
| 32 | 未换页或更换条目时复用网格和事件，更新焦点和失效样式，复用分页点，图例和尺寸说明跳过相同内容。离线样板自检通过。 |

当前壁纸中央、默认材质、3×3 示例名称与空态的同位像素测量。黑白控制帧筛出覆盖率约 90% 以上的字芯，用含文字帧与保留投影的无字帧求亮度比。数值为局部诊断，不能代替不同壁纸、字号与显示器的可读性验收。

| 场景 | 原中位数 | 最终中位数 | 最终第 10 百分位 |
|---|---:|---:|---:|
| 深色名称 | 6.19 | 15.58 | 12.65 |
| 浅色名称 | 4.00 | 12.15 | 10.06 |
| 深色空态 | 3.77 | 10.29 | 7.60 |
| 浅色空态 | 2.43 | 7.63 | 6.58 |

### 未覆盖与已暂缓

真实热键冲突、后台激活竞争、双屏和高 DPI 实机、长时间性能、真实断网拔盘、Win+D、UAC、托管 CI 仍待验收。没有自动恢复未知备份、变更旧配置语义、重写 Git 历史、删除实验渲染路径或更改已暂缓的透明区命中行为。同步日志锁、窗口头文件耦合、测试目录组织和本机调试通道仍有维护空间。

## 12 月 26 日第一轮复核与修复

**两项 P1 已复现并修复。** 下方 12 月 25 日的 34 项清单、行号、计数和工作区记录保留作修复前快照。表中“已改”表示代码已更新，末列注明当时尚缺的验证。

[最终门禁日志与二进制 SHA-256](evidence/ANIM-scale-gate-rev26-final-20261226-1243.log) · [前一轮门禁](evidence/ANIM-scale-gate-rev26-20261226-1241.log)

Release、slim、B1 基线及离线样板自检通过。最终选跑 9 支正例共 995 项，0 失败，另跑玻璃负例。前期单跑 widget 时 D54 抖动率曾达 9.9%，后续两轮均 331/331，保留偶发风险。本轮没有运行强杀、崩溃转储、安装覆盖或真实输入测试。

| REV | 结论 | 证据及边界 |
|---|---|---|
| 01 | 已修复 | 原计数漂移属实。新增断言后 widget 331、render 209、drop 73、config 73、layout 81。 |
| 02 | 已修复 | 本机还复现了 0xC0000005。按截图实际尺寸映射并夹取坐标后通过。棋盘按同像素开关色散取差，正常值 59，破坏值 0。无背板两次逐像素一致。UTF-8 报告，负例只允许 GS-03 单独失败，模拟 GS-04 被拒绝。 |
| 03 | 仍待实测 | 渲染通过不能证明真实壁纸上两种主题都达到 4.5∶1。 |
| 04 | 已改 | 复制完成时汇总失败文件，提示首个文件名及数量。drop 73 项通过，未拔盘实测。 |
| 05 | 已改 | 备用 ID 预注册，冲突时不保存，保存失败释放新键。旧键留到提交成功。未实机制造全局热键冲突。 |
| 06 | 部分改善 | 仅确认前台后设置焦点，并在激活后才允许失焦关闭。未复现真实焦点争抢，短暂激活后失焦仍可能关闭。 |
| 07 | 增加找回入口 | 退出后运行 `pwsh -File tools/list-owned-backups.ps1`，按 Backup、Original、OriginalExists 核对后可另存副本。临时夹具识别 1 个有效候选，保留全部 3 个文件。只读列举，不验证归属、不自动恢复撤销栈。 |
| 08 | 已修复 | 临时路径按目标派生，用 CREATE_NEW，恢复只匹配对应数字后缀。新增自定义配置恢复和无关文件保留断言。未改变系统长路径限制。 |
| 09 | 待验收 | 目标设备启动、资源、长期运行与环境矩阵仍缺实测。 |
| 10 | 已改 | 移除按进程名强杀，门禁支持 -Only 和独立临时目录。增加 Windows CI 配置与布局冒烟，未在托管运行器执行。桌面探针仍需交互环境。 |
| 11 | 部分改善 | 移除重定向逐行强刷，普通文件日志按写入间隔批量刷新，警告、错误、读取当前日志与关闭时刷新。仍有同步锁，异常退出可能丢失缓冲尾部。 |
| 12 | 保留维护项 | FolderWindow.h 仍有 81 处 ForTest。slim 构建成功，未改类布局。 |
| 13 | 部分改善 | 移除 g_app，托盘和管道复用动作分派，保留托盘交互退出确认。其余资源维护项未展开。 |
| 14–16 | 保留维护项 | 确认窗口头文件直接依赖 b5、实验呈现路径和 CMake 递归收集仍在。未重排目录、移除实验路径或合并工厂。 |
| 17 | 部分修复 | 16、20 项矩阵按实际数量循环填图，0 项保持为空。中心位移仍为诊断值。 |
| 18 | 保留兼容 | 预留配置字段与双存名称存在，未迁移旧 schema。 |
| 19 | 已改 | 拒绝相对 APPDATA，改用 LocalAppData 兜底，均不可用时停止启动。未破坏用户目录环境来触发此分支。 |
| 20 | 已修复 | 半径夹取计入活动放大倍数。新增 96、120、144、192 DPI 几何断言。原报告的视觉重叠程度未实测。 |
| 21 | 已改 | 有效目标缺图标时绘制文档轮廓，夹具区分取图失败与路径失效。未做人工观感验收。 |
| 22 | 需产品决策 | 当前遵循固定容量，未改变分页和动画几何。 |
| 23 | 已改 | 设置面板随浅、深、自动主题绘制，与挂件共用系统主题查询。settings 95 项通过，未做全色板人工验收。 |
| 24 | 保留观察 | 几何命中存在 None 分支。尚无本轮实测证明完全透明像素会吞掉点击，未改命中规则。 |
| 25 | 已改 | 启动加 `--redact-paths` 隐藏含盘符或 UNC 路径的整条日志，默认关闭。重定向验证出现隐藏标记且无夹具目录。相对路径、既有日志及独立报告仍需另查。 |
| 26 | 部分改善 | 两个新建入口在建窗失败时撤回新增配置并提示。启动阶段错误反馈仍待补齐。 |
| 27 | 部分改善 | 安装等待已有进程退出，5 秒超时中止。仅验证脚本语法，未实际安装、签名或增设升级回滚。 |
| 28 | 部分改善 | 错误 87 的根因是标志传入打开模式。移至管道模式并去掉降级，改用消息边界、读超时及输入校验。管道创建测试通过，同用户客户端身份授权未解决。 |
| 29 | 部分改善 | 共用名称行高、活动圆点比例，移除两项无引用间距常量。 |
| 30 | 维护项 | 跟踪证据 794 份，未删历史证据或改写 Git 历史。 |
| 31 | 已改 | 样板滑块按帧合并，玻璃参数未变时跳过重建。 |
| 32 | 部分改善 | 统一初始重绘、合并滚轮和 resize、校验 pos。仍有 DOM 重建，未发现可据此判定的注入缺陷。 |
| 33 | 部分改善 | Edge 自选端口，从独立配置目录读取 DevToolsActivePort。自检通过，调试期间仍有本机访问窗口。 |
| 34 | 记录 | 工作区原有未提交内容仍在，门禁证据绑定 exe 哈希。未替其他改动提交或清理。 |

---

## 12 月 25 日原始复核记录

> **本文定位**：这是当前唯一的未决问题与验收待办总清单。各带日期的审查/审计报告保留当时的实测与修复过程（作为历史证据），其中“当前未修”等表述不再代表当前状态；本报告已从当前清单移除已确认解决项，并在 §3 留下简要核验依据。
> **复核对象与基线**：HEAD `2daee87` + 当前本地未提交工作区。复核时 `git status --porcelain` 共 81 条记录（29 个已跟踪文件修改、52 个未跟踪条目，未跟踪目录按折叠条目计）。本次只改审查文档与问题登记状态，未改产品/测试源码，未提交任何文件。
> **被测二进制**：`build/bin/MacFolder.exe`，mtime `2026-12-25 21:46:04`（最新源码 mtime `21:45:59`，二进制较新），SHA-256 `689a364166b92df5b91cb0492dd2460fc8dd34f365d57ea77a392795f23aa1ed`。
> **本轮实测证据**：[AUDIT-review-recheck-20261225.log](evidence/AUDIT-review-recheck-20261225.log)；2026-12-23 第五部分定向复检见 [P5-review-20261223-1331.log](evidence/P5-review-20261223-1331.log)。

## 0. 结论速览

- 核对了 **6 份带日期审查/审计报告共 84 条原始编号项**（含跨报告同源重复），外加旧 `current-status.md` 的 13 条修复声明、5 类待验收/暂缓项，并回查 `known-issues.md` 关联条目与当前源码。
- **当前仍跟踪 34 项**：**P1×2、P2×9、P3×23**。状态口径包含 `未解决`、`部分解决`、`待验证`、`待拍板`、`暂缓`、`未处理`（流程项）；其中只有 2 项是门禁判据/负向证明失真（REV-01、REV-02），当前复核未发现新的已证实产品崩溃或配置数据覆盖缺陷。
- **已解决项全部移出当前清单**，简要依据见 §4。跨报告同源项合并为一个当前条目，来源列保留全部原编号。
- **本轮重要纠偏**：
  1. 旧 `current-status.md` 写“两种主题使用反色投影”——源码属实（`contentDark=true` 是深色内容档/白字，画黑色暗影；`false` 为浅主题深字，画亮影），但真实壁纸下的 WCAG 对比度未重测，故保留为 REV-03 待验证，不误判已验收。
  2. 旧 `current-status.md` 把拖放问题整体标为已修复——并发改名冲突确已解决，但后台单文件复制失败仍只删占位、不提示用户，并走“拖入完成”落盘（REV-04）。
  3. 旧报告称 `run-gate` 计数已对齐、`KI-307`/`glass-snapshot` 为旧状态——当前 `run-gate.ps1` 又有 3 支 `Expect` 落后实测（REV-01）；`glass-snapshot` 不再 `0xC0000005` 崩溃，但正例稳定 `fail=1`、破坏组目标色散断言不红（REV-02）。
  4. `known-issues.md` 的 KI-040、KI-042、KI-043、KI-307 状态格滞后于代码，本次只追加闭合说明（历史文字保留）。

### 严重度与状态口径

- **P1（高）**：导致门禁/验收结论失真或负向证明失效；优先于发布与全量验收处理。
- **P2（中）**：用户可见功能/反馈缺陷、持久化或跨重启边界风险、环境验收缺口、持续性能阻塞点。
- **P3（低）**：局部视觉细节、架构/代码卫生、局部安全加固、非交付设计样板的性能与脚本问题。原报告中只作用于离线 HTML 样板的问题统一降为 P3（不影响 C++ 产品）。
- **状态**：`未解决` = 缺陷代码/缺口仍在；`部分解决` = 原问题的一部分已修、残余明确列出；`待验证` = 实现已做但缺指定环境实测，不能宣称关闭；`待拍板` / `暂缓` = 需产品决定或已登记不改；`未处理` = 工作区流程状态。

---

## 1. 本轮实跑与静态核验摘要

在临时目录直接运行当前 `build/bin/MacFolder.exe`（参数与 `run-gate.ps1` 相同），未覆盖 `docs/evidence/` 旧证据：

| 门禁/探针 | 退出码 | 报告 `checks= / fail=` | 与 `run-gate.ps1` 对照 |
|---|---:|---|---|
| `--test-render` | 0 | **208 / 0** | `Expect=192` ⇒ 会判 `COUNT-MISMATCH`（REV-01） |
| `--test-layout` | 0 | 80 / 0 | 一致 |
| `--test-widget` | 0 | **331 / 0** | `Expect=324` ⇒ 会判 `COUNT-MISMATCH`（REV-01）；本轮未复现 KI-187② 偶发 |
| `--test-settings` | 0 | 95 / 0 | 一致 |
| `--test-drop` | 0 | **73 / 0** | `Expect=71` ⇒ 会判 `COUNT-MISMATCH`（REV-01） |
| `--test-undo` | 0 | 60 / 0 | 一致 |
| `--test-config` | 0 | 72 / 0 | 一致 |
| `--test-app` | 0 | 69 / 0 | 一致 |
| `--test-material` | 0 | 39 / 0 | 一致 |
| `--test-capture` | 0 | 未核对汇总行 | 本轮通过 |
| `--probe-glass-snapshot` | **2** | **4 / 1** | 正例第 4 条失败（REV-02） |
| `--probe-glass-snapshot-break` | **2** | **4 / 2** | exit=2 会被判 `RED-AS-EXPECTED`，但目标色散断言仍绿（REV-02） |

说明：render/layout/widget 报告各有 1 行 `[自证]` 故意失败文本，`fail=0` 才是有效失败计数。前 9 支有汇总行的门禁实际合计 **1027 项 / fail=0**，而脚本对这 9 支的 `Expect` 合计为 **1002**。

未直接执行全量 `run-gate.ps1`：脚本第 139 行会 `Stop-Process` 强杀所有 `MacFolder.exe`；且上述 3 支计数不一致与 `probe-glass-snapshot` 正例失败已由源码判据和单跑实测确认，跑全量只会重复得到 RED。`--test-crash` 属破坏性探针，本轮不重跑，KI-307 以代码与脚本核对为据。

---

## 2. 当前未解决问题与待办清单（34 项）

### P1（2 项）

| 编号 | 来源 | 严重程度 | 处理状态 | 文件位置 | 问题与影响范围 |
|---|---|---|---|---|---|
| **REV-01** | 排查 P1-7（计数部分复发） | P1 | 未解决（本轮实测复现） | `tools/recheck/run-gate.ps1:62-63,69`（`Expect` 324 / 192 / 71），判据 `:160-173,188`；新增断言在未提交的 `src/probe/ProbeWidget/*`、`ProbeRender/*`、`ProbeB5/DropCopy.cpp` | 当前实测报告为 widget **331**、render **208**、drop **73**，均比 `Expect` 多，但三者单跑均 `exit=0 fail=0`。按脚本判据全量门禁必把这 3 支判 RED 并置 `$anyFail=true`，同时 `$totalChecks` 不计入它们。影响：全量门禁结论失真，12-25 探针工作被脚本误报为回归。修法：确认新增断言为预期后同步 `Expect`（或改为从报告生成计数），并做一次计数负向证明。 |
| **REV-02** | 历史 `probe-glass-snapshot` 异常（§107/108 原记 `0xC0000005`，形态已变） | P1 | 未解决（正例红 + 破坏组假证明） | `src/probe/ProbeGlassSnapshot.cpp:105-108,188-190,294-305,352-356`；`src/ui/GlassShader.cpp:308-310,332-341`；`tools/recheck/run-gate.ps1:103-104,173-186` | ① 正例 `checks=4 fail=1`：第 4 条要求“无背板 `maxChromaNo<=2`”，实测 **19**（无背板也有蓝色天光/高光 `(186,226,255)`、`(176,211,255)`，总 `\|R−B\|` 本就不为 0）。② 破坏组 `injectBreak` 后第 3 条色散断言仍 `OK`（`合成=19>8`），红的是第 2、4 条；脚本只看 `exit=2` 且 `fail>0`，会把非目标红误判为色散负向证明通过。③ 报告文件把非 ASCII 写成 `?`，文本证据不可读。影响：`run-gate` 正例红、D77 色散门禁 0 假绿。修法：用无背板差分或位移前后棋盘格位置判色散，限定破坏组必须红的具体断言编号，报告改 UTF-8 写出。 |

### P2（9 项）

| 编号 | 来源 | 严重程度 | 处理状态 | 文件位置 | 问题与影响范围 |
|---|---|---|---|---|---|
| **REV-03** | 10-22 P1-3；12-07 A-2 / A-3；旧状态页“真实壁纸文字对比度” | P2 | 待验证（代码已做，效果未实测达标） | `src/ui/Renderer/FrameDispatch.cpp:194-207`（`DrawContentText`）；像素断言 `src/probe/ProbeRender/StateMatrix.cpp:132-167` | 展开态条目名与空态文案已实现反色投影：白字配黑影、深字配亮影（`contentDark=true` 指深色主题白字），对照像素测试通过（render 208/0）。但 12-07 实测亮背板白字 **1.78:1**、浅主题深字 **2.18:1** 后，未在真实壁纸下重测对比度比值，投影后是否达到 WCAG 4.5:1（或约定阈值）未知。影响：亮壁纸下主内容名称/空态可读性仍不确定。 |
| **REV-04** | 排查 P2-8（残余）、P3-3（部分） | P2 | 部分解决 | `src/b5/DropCopyService.cpp:31-62,111-125,149-177`；`src/ui/FolderWindowB5.cpp:238-245,261-273` | 原并发覆盖/同名冲突已修：每批独立 `.mf-<GUID>.part` 暂存、句柄非覆盖原子改名、重名自动加 `n-` 前缀，单批内串行。残余：**已启动的后台复制若单文件失败**（断网、拔盘、权限/占用），`ApplyResults` 只记日志并从 `model_` 删除占位（`:162-165`），只要 `changed=true`（含失败导致的删除），`PumpDropCompletions` 就调用 `ApplyModelAndPersist(L"拖入完成")`（`FolderWindowB5.cpp:272`），**无气泡/toast 告知哪个文件失败**。只有 `Start` 线程创建失败有提示（`:245`）。影响：用户看到条目消失、误以为导入完成；源文件本身不被删除。 |
| **REV-05** | 排查 P2-6 | P2 | 未解决 | `src/main.cpp:620-627`（`ReRegisterHotkey`），`:632-658,691`（`ApplySettingsChange`） | 仍先 `UnregisterHotKey` 旧键再注册新键，新键被占用时旧键不恢复；且 `Persist` 在注册热键**之前**已成功，失败后只弹气泡并在 `:691` `return true`，面板 `CommitOrRollback` 收到成功而不回滚，配置里保留冲突热键。影响：一次热键冲突会同时丢失原可用热键（当前会话）和落盘配置（重启后仍冲突），需手动重选。 |
| **REV-06** | 排查 P2-7 | P2 | 未解决（代码路径仍在，未实机触发） | `src/ui/SettingsWindow.cpp:344-363,1185-1188` | `ShowAt` 仍用 `SetForegroundWindow` + `SetFocus`（此前 `SWP_NOACTIVATE`），`WM_ACTIVATE(WA_INACTIVE)` 无前台/来源判断直接 `Hide()`。影响：从托盘/管道/后台焦点状态打开设置面板时，若系统不允许抢占前台或激活被其它窗口抢走，面板可能“打开即消失”。 |
| **REV-07** | 排查 P2-9 | P2 | 未解决 | `src/b5/ItemStorage.cpp:26-30,33-48,54-67`；`src/ui/FolderWindow.cpp:259-267`；`src/ui/FolderWindowB5.cpp:485` 附近 | 备份仍只记在内存 `ownedBackups_`（文件名 `.<原名>.b5bak-<pid>-<seq>`），`Clear()` 只在窗口 `Destroy` 清本实例列表，启动无跨进程恢复台账/清单；恢复返回 `Retry` 的备份被移出 `ownedBackups_` 防止误删，但进程退出后内存撤销栈也消失。影响：进程在“移除 owned 条目已备份、尚未撤销”时崩溃，或恢复重试中退出，重启后原文件以隐藏/点开头备份名留在 `owned` 目录，既不回到面板也不自动还原。注意：为安全起见不盲删未知文件是对的，缺的是可恢复清单或用户找回入口。 |
| **REV-08** | 排查 P2-11 | P2 | 未解决 | `src/config/ConfigStore.cpp:467-495`（临时清理/恢复 glob），`:788-790`（`WriteFileAtomic` 临时名） | 临时名仍硬编码 `dir\folders.json.tmp.<pid>`（`_snwprintf_s` 写入 `wchar_t tmpName[MAX_PATH]`，`_TRUNCATE` 静默截断），不按目标文件 `path` 派生。影响：① `--config=<非 folders.json>` 在同一目录写自己的配置时，临时文件仍叫 `folders.json.tmp.<pid>`；崩溃后恢复分支被 `FileNameOf(path)==L"folders.json"`（`:486`）挡住，自定义配置的遗留临时文件既不按自身名匹配也不能自动恢复；② 长目录下临时路径被静默截断，可能指向错误位置或创建失败。 |
| **REV-09** | 旧状态页待验收 A1/A4/A6/A9/A12/A18、网络/拔盘；R6-08（A4 与轮询预算） | P2 | 待验证 | [B8 验收清单](B8-验收清单-20261130.md)；`src/ui/FolderWindow/HoverAndFeedback.cpp:209-220`；`src/ui/FolderWindow/Internal.h:33`（`kProcessPollMs=2000`）；`src/shell/ProcessWatcher.cpp:71` | 仍缺目标机器与真实环境复测：A1 启动、A4 收起/展开资源（展开时每 2s `EnumProcesses` + 路径查询只在展开期跑，但其 CPU 占用未实测入账）、A6/A12/A18 高 DPI/双屏/贴边矩阵、A9 Win+D/全屏/UAC 人工场景，以及真实网络断连与移动硬盘拔出（当前覆盖受控取消与超时）。影响：发布验收条件未闭环，不能宣称整体验收完成。 |
| **REV-10** | 排查 P1-7（CI/真实桌面部分） | P2 | 未解决 | `tools/recheck/run-gate.ps1:120-139`（新鲜度检查与 `:139` 强杀进程），`:60-104` | 仍无无头 CI 工作流，多支门禁绑定本机 DPI、真实桌面/壁纸/焦点窗口；`run-gate.ps1:139` 每支前 `Get-Process MacFolder \| Stop-Process -Force` 强杀全部实例而非仅测试夹具实例。影响：无法安全在开发者正在使用挂件时跑全量门禁，也无法直接搬进标准 CI；本轮因此只用临时目录逐支运行。另 `KI-187②` 在历史全量负载下偶发红（本轮单跑未复现），仍属偶发观察项。 |
| **REV-11** | 排查 P2-14；10-22 P2-2（残余） | P2 | 部分解决（触发频率大降，机制未变） | `src/common/Log.cpp:77-82,97-102,111-115`；已改善处 `src/ui/FolderWindow/LayoutAndHitTest.cpp:172-186`、`src/ui/FolderWindow/Backdrop.cpp:45` | 10-22 的拖动日志风暴与拖动预热重订阅已压下（`skipContentIfUnchanged` 时不打 420 字符 relayout 日志，`drag_.active` 时不预热）。残余机制未改：`Log::Write` 全程持全局 `g_mu`，重定向 stdout 每行 `FlushFileBuffers`、文件日志每行 `fflush`，UI/背板/快照等工作线程共用。影响：日志密集或磁盘过滤驱动慢时仍可能互相阻塞 UI/渲染线程。 |

### P3（23 项）

| 编号 | 来源 | 严重程度 | 处理状态 | 文件位置 | 问题与影响范围 |
|---|---|---|---|---|---|
| **REV-12** | 排查 P1-1 / P2-18（默认 ON 部分已解决） | P3 | 部分解决 | `CMakeLists.txt:39-50`；`src/ui/FolderWindow.h`（如 `:157-372` 及未 `#ifdef MF_WITH_PROBES` 包裹的成员区） | 已解决部分：`MF_WITH_PROBES` 默认改为 `OFF`，`CMakePresets.json` 区分 `dev`/`test`/`experimental`/`release`，`build-slim` 剔除 `src/probe/*.cpp` 并用 `NoProbeDispatch` 拒绝探针参数，`package.ps1` 探测非瘦身包。残余：`FolderWindow.h` 共出现 81 处 `ForTest`，其中 **61 行相关声明/内联方法未被 `MF_WITH_PROBES` 包裹**（含 `growAnimForTest_` 等测试字段），仍编进发布类的对象布局。影响：发布类内存布局与测试状态耦合、维护噪音；不影响探针入口已剔除的结论。 |
| **REV-13** | 排查 P2-1、P2-5（命令分派/版本号部分） | P3 | 部分解决 | `src/main.cpp:88,185-195,724-780,968-970`；`assets/MacFolder.rc:20,34` | 已改善：管道线程不再直接调托盘 UI，改为 `PostMessageW(trayWnd, WM_APP_CMD)` 回主线程。残余：`g_app` 全局指针仍在；`HandleAppCmd`（`:724-753`）与 `HandleTrayCommand`（`:755-780`）两张 switch 表重复维护同一组 Show/Hide/New/Settings/About/Quit 动作；`ShowAbout` 注释声称以 VERSIONINFO 为权威来源，正文仍硬编码 `L"版本 0.1.0"`（当前恰与 `.rc` 的 `0.1.0.0` 数值一致，但升版本仍需手改两处）。影响：维护期易漏同步或版本文案漂移。 |
| **REV-14** | 排查 P2-4；旧状态页 12（残余） | P3 | 部分解决 | `src/ui/FolderWindow.h:24-30` 及成员声明（`copies_`/`backups_`/`model_` 等） | 复制服务、配置提交和备份逻辑已抽出到 `b5/DropCopyService.cpp`、`b5/ItemStorage.cpp`（原职责混杂已改善），但 `FolderWindow.h` 仍直接包含 7 个 `b5/*`、`config/ConfigStore.h` 头并持有其具体类型成员。影响：UI 层头文件仍与条目/撤销/存储实现层编译耦合；进一步拆分动画/消息/菜单属暂缓项。 |
| **REV-15** | 排查 P1-2、P2-5（双背景/双工厂部分） | P3 | 部分解决 | `src/main.cpp:1020-1022`；`src/ui/FolderWindow/Backdrop.cpp:97-135,186`；`src/ui/FolderWindow.h:33-35`；`src/ui/SettingsWindow.cpp:265`；`src/ui/Renderer.cpp:65` | 已解决主风险：`main.cpp` 不再启动 `CaptureService`（0 引用），D77 桌面快照进渲染器不再被 `capture_` 空指针卡住（`Presentation.cpp` KI-230 修复），`StartBackdropCapture` 走 D77 宿主快照且不设 WDA。残余：`--dcomp` 实验开关仍可从产品命令行启用，`GpuGlass`/`CompositionHost` 与 `StartBackdropCaptureLegacy`/`FollowBackdrop` 仍编进产品；`SettingsWindow` 与 `Renderer` 各自创建 `D2D1CreateFactory`。D74“产品不读屏/保留 Legacy 供恢复”属用户裁定，不当作功能 bug，仅保留编译面与维护成本 P3。 |
| **REV-16** | 排查 P2-3、P2-18（GLOB 部分） | P3 | 未解决 | `CMakeLists.txt:29-49`；`src/b5/`；`src/probe/`；`tools/no-probes/NoProbeDispatch.cpp` | `src/b5` 仍以批次号命名；`src/probe` 留在 `src/` 内；`file(GLOB_RECURSE ...)` 隐式收源，且因 glob 需要特判把 `NoProbeDispatch.cpp` 放在 `tools/`。影响：目录语义与显式源清单可移植性（新增/移动文件依赖 CMake 重配与特判）。 |
| **REV-17** | 10-22 P2-4（残余）；排查 P2-15；KI-313/314 负向证明缺口 | P3 | 部分解决 | `src/probe/ProbeRender.cpp:32-43`；`src/probe/ProbeRender/StateMatrix.cpp:60`；`src/probe/ProbeWidget/TextAndCollapse.cpp:318-320`；`src/probe/ProbeShots.cpp:264-268`；`tools/recheck/run-gate.ps1:60-104` | 非方形端点 ε 断言盲区已由 KI-169 补齐（已解决），但以下仍在：① `CollectIcons` 固定 10 个源（含 1 个坏路径），`nItems=min(icons.size(), c.items)` 使 `4x4(16项)`/`5x4(20项)` 只传 **10** 项，文件名仍与内容数不符；② `相邻帧窗口中心位移最大值` 仍只 `gate.Row` 诊断、不进 FAIL 断言；③ `--probe-shots` 仍用默认空 `FolderWindow`（不注入条目），收起截图看不到微预览；④ `common/`、`shell/` 部分逻辑仅被间接覆盖，独立 shell 探针与 `--dcomp` 不在常规 `run-gate`；⑤ X-06 的 `GlobalAlloc/SetClipboardData` 失败、X-07 的 `Flush/Close` 失败分支无确定性失败注入负向证明（代码修复已核对）。影响：同类视觉/覆盖回归存在漏检面。 |
| **REV-18** | 排查 P2-10；12-07 B-4 | P3 | 部分解决 | `src/config/ConfigStore.h:84,102-103`；`src/config/ConfigStore.cpp:186,211,311-313,729-730`；`src/ui/SettingsWindow.cpp:167-175`；`src/main.cpp:455-456,488,562` | 已解决：`coexistWarn`、`portable` 在 UI `RowIsWriteOnly` 显式标为写而不读。残余：① `onboardingDone` 仍落盘/读取（F10 缓议），但无 RowId、不在 `RowIsWriteOnly`，界面上完全看不到这个写而不读字段，与 `SettingsWindow` 自己的纪律 3 不一致；② `FolderConfig::sourceMode` 与 `FolderConfig::sourcePath` 仅做配置读写，业务代码无消费方（注意 `Item::sourcePath` 是另一字段，正在使用）；③ `FolderConfig.name` 与 `label` 仍双写双存，靠各调用点手工保持 `nf.label=nf.name`。影响：schema 噪音与后续误读风险。 |
| **REV-19** | 排查 P3-5 | P3 | 未解决 | `src/config/ConfigStore.cpp:27-33` | `APPDATA` 读取失败时仍回退相对路径 `L".\\MacFolder"`。影响：少数环境变量缺失/损坏场景下，数据根随进程工作目录漂移（快捷方式不同工作目录会读写不同配置）；`settings.portable` 写而不读已并入 REV-18。 |
| **REV-20** | 12-07 C-2 | P3 | 未解决 | `src/ui/LayoutEngine.cpp:389-395`；`src/ui/Renderer/ExpandedItems.cpp:539-543` | 圆心仍在 `panel.b - bottomMargin/2`、基础半径按 `(M-1)/2` 夹取，而渲染器活动圆点半径再乘至 `1.15` 倍（`1+0.15*weight`）。以 120dpi `M≈10px` 估算：格底在 `panel.b-10`，活动圆点顶约 `panel.b-9.31`，间隙仍约 **0.69px**。影响：多页时底部分页点与最后一行格子视觉上接近相切（本轮按公式复核，未重拍实机截图）。 |
| **REV-21** | 10-22 P3-1；12-07 C-3 | P3 | 未解决 | `src/ui/Theme.h:168`；`src/ui/Renderer/ExpandedItems.cpp:424-428,447-458`；`src/ui/FolderWindow.cpp:391-395`；夹具对照 `src/probe/ProbeRender.cpp:56` | 路径存在但图标提取失败时，产品明确 `missing` 保持 `false` 只画 `iconFallback` 方块，而 `Theme.h` 该色 alpha 仍为 **0.12**，浅玻璃上仍很淡；黄色 `!` 徽标只在 `it.missing=true` 时画。探针 `CollectIcons` 反而把取图失败直接设成 `missing=true`，测不到这条真实产品分支。影响：“程序还在但图标丢了”的条目看起来像空白格。 |
| **REV-22** | 10-22 P3-3；12-07 B-3 | P3 | 待拍板（代码未改） | `src/ui/LayoutEngine.cpp:258-265,281-282` | 展开 `cols/rows` 仍只取 `in.grid`，不按当前页条目数收缩：5×4 只有 9 项时仍展开约 445×360，下半留大片空玻璃。D2 把 `grid` 定义为每文件夹可配网格容量，但未明确拍板“固定容量留白”还是“按条目行数收缩”；后者会改变分页容量语义与形变几何。 |
| **REV-23** | 12-07 C-4 | P3 | 未解决 | `src/ui/SettingsWindow.cpp:50-64`（14 个编译期深色常量） | 设置面板颜色仍是固定深底白字调色板，绘制路径不按 `settings.theme` 切换面板配色。影响：挂件内容切到浅色主题（深字）后，设置面板仍为深色面板，整体明暗风格不一致（功能与可读性未失效）。 |
| **REV-24** | `known-issues` KI-298（与 10-22 P2-3 外投影/固定画布相关） | P3 | 暂缓（仅登记，已决定不改） | `src/ui/FolderWindow/LayoutAndHitTest.cpp:336-382`；`src/main.cpp:538`（`SetShadowMarginDip(10)`） | 固定动画画布与 10 DIP 外投影边距使窗口含 alpha=0 透明区；分层窗无 alpha 穿透，动画期“画布内、玻璃外”的点击落在 `None` 分支被窗口吞掉且无反馈。外投影可见性已修复（`Renderer.cpp:320-326`），此处只保留已登记的命中代价。 |
| **REV-25** | 排查 P3-4 | P3 | 未解决 | `src/b5/DropCopyService.cpp:163,175`；`src/ui/FolderWindowB5.cpp` 拖放/路径日志；保留策略 `src/common/Log.cpp:118-123` | 拖入、启动、落盘等日志仍记录完整本地路径，无路径脱敏开关；日志本地保留上限为 24MB / 40 个 / 7 天。范围仅限本机 `%APPDATA%\MacFolder`（同 Windows 用户可读，代码无外传）。影响：共享日志或打包诊断目录时可能带出用户名/目录结构。 |
| **REV-26** | 排查 P3-3（残余） | P3 | 部分解决 | `src/main.cpp:461,571`（忽略 `CreateWidget` 返回值），`:890-898`（启动建窗失败处理） | 已改善：配置落盘失败有 Error + 托盘气泡并回滚，拖入线程启动失败有 `ShowFeedback`，复制路径失败有日志/返回值。残余：新建文件夹菜单/托盘入口在已 `Persist` 新文件夹后忽略 `CreateWidget` 失败，仍打印“新建文件夹”成功日志；启动时个别窗口创建失败只写日志，全部失败时 `return 1` 退出且无弹窗提示。影响：极端窗口资源/创建失败下用户看到文件夹没出现或程序直接退出而不知原因。 |
| **REV-27** | 排查 P2-17 | P3 | 未解决（因失败会中止而降 P3） | `tools/install.ps1:26-41,48-59`；对照 `tools/uninstall.ps1:55-59`；`tools/package.ps1` | 安装脚本发 `quit` 后仍固定 `Start-Sleep 800` 即 `Copy-Item -Force`（卸载脚本已有 5s 轮询循环，安装未复用）；因 `$ErrorActionPreference='Stop'`，未退出导致文件锁定时会报错中止而非静默写坏，故由 P2 降 P3。仍无“应用和功能”卸载注册项、无代码签名、无升级/回滚机制。影响：可选安装/发布流程体验与企业部署完整性。 |
| **REV-28** | 排查 P3-1 | P3 | 部分解决 | `src/app/SingleInstance.cpp:24-48,80-100`；`src/main.cpp:965-970` | 已尝试 `PIPE_REJECT_REMOTE_CLIENTS` 拒绝远程客户端，但本机返回 87 时会去掉该标志重建（远程面交由 SMB/系统策略兜底）；服务端仍是单帧 2048 `wchar_t` 缓冲读、无长度头，也不校验客户端 PID/用户 SID，`quit`/`newfolder` 等文本指令直接执行。影响：本机同会话其它进程可向管道发命令退出或改动窗口；属本地可用性/加固边界，不是提权漏洞。 |
| **REV-29** | 排查 P2-12、P2-13；12-07 C-5 | P3 | 部分解决 | `src/ui/LayoutEngine.h:225,239-245` vs `src/ui/Renderer.h:389`；`src/main.cpp:653-689`；`src/config/ConfigStore.h:40`；`src/ui/SettingsWindow.h:10,79` | 拆分后总文件膨胀下降，但手工同步与死常量仍在：`kNameLineDip` 在 `LayoutEngine.h:225` 与 `Renderer.h:389` 各定义一份；`kAnchorGapDip`/`kFlipGapDip`/`kDotsBottomDip`/`kDotsBandDip`/`kNudgeStepDip` 在 `LayoutEngine.h:239-245` 全库零引用；`ApplySettingsChange` 仍按裸字符串 `what`（`hotkey`/`theme`/...）分派。过期注释仍写 `9 字段`（`ConfigStore.h:40`，实际 12）、`9 行`（`SettingsWindow.h:79`，实际 `kRowCount=12`）、`theme（待 B7b）`（`SettingsWindow.h:10`，早已生效）。影响：误导后续维护/审计。 |
| **REV-30** | 排查 P1-3 | P3 | 部分缓解（README 部分已解决） | `docs/evidence/`；`.git/`；归档工具 `tools/agent/read-evidence.ps1` | 12-20 后未跟踪垃圾 378.19 MiB 已清；提交 `691f85f` 又归档了 484 份历史日志/截图，跟踪的 `docs/evidence` 从 1,296 文件约 31 MB 降到 **794 文件 / 17.56 MB**；`README.md` 已从 61 KB 精简为 **2.95 KB（58 行）**，旧快照移入 `docs/README-history-20261223.md`。残余：`docs/evidence` 仍有 17.56 MB 被跟踪文件，`.git` 历史库约 **67.3 MB**（历史 blob 不会因归档消失）。影响：克隆体积与证据管理成本，不影响运行。 |
| **REV-31** | 代码审查 PF-01、PF-02（原 P1） | P3 | 未解决 | `design/MacFolder-UI样板-v2.html:908-916,1002-1015` | **仅作用于 `design/` 离线 HTML 样板，不影响 C++ 产品**：滑块 `pointermove` 仍每个事件 `set→apply`（`:913-915`），`apply` 在折射参数变时直接 `reapplyAllGlass()`；`reapplyAllGlass` 仍无参数指纹短路，逐个 `destroyGlass` 再 `applyGlass`（`:1013-1014`）。影响：在浏览器里拖样板滑块时重复计算 SVG 位移图与滤镜，掉帧。 |
| **REV-32** | 代码审查 PF-03…PF-06、SEC-01、SEC-06 | P3 | 未解决（合并同源低风险项） | `design/MacFolder-UI样板-v2.html:657-687`（PF-06/SEC-01），`:857-862`（PF-04），`:1079-1083,1088,1102`（SEC-06/PF-03），`:1104`（PF-05），`:1065`（SEC-01） | **仅 HTML 样板**：① 启动仍在 `:1083`、`:1088`（expanded 参数时）、`:1102` 跑三次 `applyLayout/renderTile/renderGrid`；② `wheel` 无 rAF 节流，连续滚轮每次重绘（注：原报告“页码原地取模不变”理由不准确，`pages>=2` 时加减取模必换页，真实残余是无节流连跳页）；③ `resize` 无节流直跑 `applyLayout/drawSpec`；④ `renderGrid` 每次重建 DOM、`renderLegend`/`drawSpec` 直灌 `innerHTML`（当前插值仅内部白名单数字/枚举，条目名走 `textContent`/`esc()`，**未证实当前 XSS**）；⑤ `?pos=` 直接 `Number()` 不判 `Number.isFinite`。 |
| **REV-33** | 代码审查 SEC-03 | P3 | 未解决 | `design/selftest-v2.ps1:64-80` | 设计自检脚本仍以 `Get-Random 9500..9899` 选端口、不先探测端口占用，启动无鉴权 `--remote-debugging-port`（绑定本机回环）并信任该端口 `/json` 返回。影响：仅本地自检期间；若随机端口撞上已有本地服务，自检可能连错目标或偶发失败，同机进程在窗口期内可连该 CDP 实例。 |
| **REV-34** | 排查 P2-16 | P3 | 未处理（流程项，不替用户提交） | 仓库根（`git status --porcelain`） | 审查开始前的快照为 29 个已跟踪文件修改 + 52 个未跟踪条目；本次审查文档/导引/证据落盘后变为 **32 个已跟踪修改 + 53 个未跟踪条目**（新增的 3 个已跟踪修改均在 `docs/`，`src/` 源码 diff 与审查前完全一致）。影响：本轮门禁与像素结果绑定到当前工作区与 exe SHA-256（见文首），不能直接绑定到某个 Git commit；这不否定源码核验结论，但影响可复现归档。 |

---

## 3. 已解决项与核验依据（已移出当前问题清单）

> 下列条目**不再出现在 §2**。行号均为 2026-12-25 当前工作区行号；门禁数字为本轮临时目录实跑结果。

| 原报告编号 / KI | 简要解决依据 |
|---|---|
| **SEC-02 / R6-01 / KI-034**：`env-check.ps1` 永绿与非终止错误放行 | `tools/env-check.ps1:25-43` `Check` 内局部 `$ErrorActionPreference='Stop'`，`:113-129` git/仓库状态做非空断言；专用负向脚本 `tools/prove-env-check-can-fail.ps1` 与 R6 证据 `R6REVIEW-env-gate-proof-20261012-1348.log` 在库。 |
| **SEC-04 / KI-035**：`Start-Process -ArgumentList` 路径无空格引号 | `tools/regression.ps1:52` 与 `tools/prove-gate-can-fail.ps1:75` 均已改为 `('"' + $path + '"')` 显式加引号。 |
| **R6-03 / KI-036**：`.gitignore` 漏证据或收 `.dmp` | `.gitignore` 已加 `*.dmp` 忽略、注释明确 `!docs/evidence/**` 是唯一证据豁免口、exe 白名单默认关闭并注明原因（KI-036 状态一致）。 |
| **R6-10 / KI-037**：代码审查 PF/SEC 未登记、C++ 红线无落点 | PF/SEC 已登记进 `known-issues.md` §8（KI-034…043）并在 `MacFolder-优化清单-v2.md` 勾销 R6-10；§4 的 8 条 C++ 红线并入设计契约附录/AGENTS 硬约束。原“未登记”状态已消除；未修的 PF/SEC 具体缺陷分别保留在 REV-31~33。 |
| **R6-02 / KI-041**：B7a 抓帧常驻循环无批次承接 | 已拆成 `B7a1-计划-抓帧常驻化` 与 `B7a2-计划-材质链` 并交付；`src/capture/CaptureService.cpp` 有独立线程、脏区、`Suspend/Resume`、`ACCESS_LOST` 重建；本轮 `--test-capture` 退出码 0。产品在 D74 下不订阅是后续用户裁定，不是原批次缺口。 |
| **R6-05 / KI-039**：三份文档菜单清单不一致导致施工无单点 | v3 文档已在 `docs/README.md` 归入历史；代码由 `TrayHost::MenuLabels()`（6 项）、`FolderWindow::PanelMenuLabels()`、`MenuLabels()` 单点提供文案与顺序，本轮 `--test-app` 69/0 通过。 |
| **R6-06 / KI-038**：settings schema 缺字段与单位漂移 | `src/config/ConfigStore.h` 当前 12 个 settings 字段含 `collapseAfterLaunch`、`grid`、`coexistWarn`；`glassStrength` 存 0–1、UI 滑块 0–100 在 UI 层换算；`expand` 已按 D60 删除；读取有白名单/区间校验，本轮 `--test-config` 72/0 通过。 |
| **R6-07 / KI-040**：拖出与撤销还原语义未定义 | `设计-v6 §7.9.1` 已定 effect 三分（copy/move/link）、目标存在性检查和条目保留/移除口径；`src/b5/UndoStack.h` 注释与 `UndoStack.cpp:32` `PlanDragOutUndo(rec, destExists, ...)` 实现该语义，`FolderWindowB5.cpp` 按移动/复制分别移除或保留条目；本轮 `--test-undo` 60/0 通过。`known-issues.md` KI-040 行已补闭合状态。 |
| **R6-09 / KI-042**：`--probe-glass-chain` 缺 580×492 余量尺寸 | `src/probe/ProbeGlassChain.cpp:257` 已含 `{L"含折射带余量 580x492", 580, 492}`，`src/probe/ProbeMaterial.cpp:158` 尺寸组也含 `580×492`；`known-issues.md` KI-042 原“待实现”状态格已补闭合依据。 |
| **R6-04 / KI-043**：6 项桌面层实验未分机器/人工判据 | `设计-v6` §6.2 已把输出分为机器可判与人工可判两组（文首 v4 修订说明亦点名 KI-043），L1 挂载实现有双路径发现且历史 `--probe-desktop-layer` `l1=PASS`（KI-044）；`known-issues.md` KI-043 行已补闭合。其中 Win+D/全屏/UAC 的人工环境复检仍是验收待办，归入 **REV-09**，不在此重复算缺陷。 |
| **10-22 P1-1 / KI-169**：非方形面板首帧压扁/末帧回弹 | `GrowRectF` 已按 D65 改为逐轴插值，`--test-widget` 有空态/非方形/方形端点 ε 断言（见 `ProbeWidget/TextAndCollapse.cpp` D38/KI-169 段）；本轮 widget 331/0 通过。 |
| **10-22 P1-2 = 12-07 A-1 / KI-299**：空态虚线框硬裁、文案贴底 | 固定 `192×92` 常量已删，改为面板四边内缩 `kEmptyDashInsetDip`（`src/ui/Renderer/ExpandedItems.cpp:557-570`），两行文案按框内可用宽高量测缩放并居中（`:586-656`）；render 断言含四边在画布内与文字不贴底，本轮 render 208/0。 |
| **12-07 B-2 / KI-300**：Toggle 命中区等于整行 | `src/ui/SettingsWindow.cpp:669-676` Toggle 分支已有 `toggleLeft = right - kToggleW*s; if (subX < toggleLeft) break;`；本轮 settings 95/0 通过（含标签区点击不改值与开关本体可翻转断言）。 |
| **12-07 C-1 / KI-301**：「启动后收起」缺提示文案 | `src/ui/SettingsWindow.cpp:192` `RowHints` 已有 `case kRowCollapse: return L"启动后自动收起为桌面块，不留在屏幕上";`，本轮 settings 95/0。 |
| **10-22 P2-1**：玻璃强度行写“写而不读 · 待 B7a-2” | `SettingsWindow.cpp:181` 现为 `case kRowGlass: return L"边缘折射带强度";`，`RowIsWriteOnly`（`:167-175`）也不再把 `kRowGlass`/`kRowTheme` 列为写而不读。 |
| **10-22 P2-3**：外侧投影被画布裁掉 | `main.cpp:538` 启用 `SetShadowMarginDip(10)`，窗口经 `InflateByShadow` 留边，`Renderer.cpp:320-326` 在 `shadowMarginPx>0` 时画外投影；10-22 的“无可见外投影”已关闭（透明边距命中代价另记 KI-298 / REV-24）。 |
| **12-07 B-1 = 10-22 P3-2**：`9+` 角标遮挡第 9 个微预览 | `src/ui/Renderer/CollapsedPreview.cpp:325` `previewCount = n > 9 ? 8 : n`，第 9 格不再画微预览；`:345-368` 直接在第 9 格位置绘制缩放适配后的 `9+` 角标。本轮 render 208/0、widget 331/0。 |
| **排查 P1-4 / KI-304**：首启默认注入含坏路径的 9 条演示项 | `src/main.cpp:394-417` 默认 `hasItems=false` 走空文件夹（空态），仅 `--demo` 给主文件夹注入演示项；原报告记录的实机日志验证在 `known-issues §106.1`。 |
| **排查 P1-5 / KI-302**：`--config`/配置损坏误删 HKCU Run 自启 | `src/main.cpp:843-869` 分支明确：`--autostart=` 显式入口才写自启；`--config` 与 `configBroken` 分支只记日志、绝不调 `ApplyAutostart`；历史实机注册表夹具验证通过。 |
| **排查 P1-6 / KI-303 + 补充审计 X-05 / KI-312**：设置落盘失败仍称生效、内存不回滚 | `src/main.cpp:638-652` `Persist` 失败即报错/弹气泡并 `return false`，不做热键/自启/玻璃等副作用；`SettingsWindow.cpp:574` 起 `CommitOrRollback` 失败把 `cfg.settings` 回滚到 `committed_` 快照（历史负向证明 8 条红在 `known-issues §108`）。本轮 settings 95/0、config 72/0。真实只读盘/满盘的物理环境验证仍未单独构造（不夸大为实机测过，代码路径与注入测试已覆盖）。 |
| **补充审计 X-01 / KI-308**：鼠标拖动基准用窗口左上导致起步跳 | `src/ui/FolderWindow/Messages.cpp:369` 已用 `drag_.startWin = hasLastPos_ ? lastPos_ : ...` 以锚点为基准；本轮 widget 331/0（含 X-01 断言）。 |
| **补充审计 X-02 / KI-309**：`WM_DPICHANGED` 再按 suggested 覆盖锚点 | `src/ui/FolderWindow/DpiAndPosition.cpp` 的 `WM_DPICHANGED` 只走 `ApplyDpiForWindow()` 单链，无第二次按 `suggested` 的 `SetWindowPos` 覆盖锚点；widget 探针断言通过。 |
| **补充审计 X-03 / KI-310**：`WM_CANCELMODE` 取消拖动不释放捕获 | `src/ui/FolderWindow/Messages.cpp:304-316` 取消图标拖动并调用 `SyncCapture()`；本轮 widget 331/0（含取消后捕获断言）。 |
| **补充审计 X-04 / KI-311**：撤销恢复覆盖同名新文件产生别名引用 | `src/b5/ItemStorage.cpp:33-49` 用 `MoveFileExW(..., 0)` 非覆盖移动，目标被占用时保留备份并返回 `Retry`，不应用错误条目映射；`FolderWindowB5.cpp:485` 处理 `Retry`；本轮 undo 60/0（含占用拒绝与重试恢复断言）。 |
| **补充审计 X-06 / KI-313**：复制路径失败报成功、`SetClipboardData` 失败泄漏 HGLOBAL | `src/ui/FolderWindowB5.cpp:772` 起逐调用检查 `OpenClipboard`/`GlobalAlloc`/`GlobalLock`/`SetClipboardData`，失败路径 `GlobalFree`，仅成功才写成功日志并返回 true；本轮 undo 60/0。⚠ 分配/放置失败的确定性注入负向证明缺口仍登记在 REV-17。 |
| **补充审计 X-07 / KI-314**：`WriteFileAtomic` 忽略 `FlushFileBuffers`/`CloseHandle` 结果 | `src/config/ConfigStore.cpp:800-810` 已检查 `flushed` 与 `closed`，失败删除临时文件并返回 false，不进入替换阶段；本轮 config 72/0。⚠ 确定性故障注入缺口登记在 REV-17。 |
| **KI-307**（旧状态页 9–11 一部分）：`test-crash` A5 宽限内未写完就杀导致抖动 | `src/probe/ProbeB6.cpp:871-874` 子进程首次保存完成后 `SetEvent`；`:922-958` 父进程每轮建独立命名事件并 `WaitForMultipleObjects` 等首写完成，再按递增相位偏移杀进程（不再按固定 400ms 猜首写），`run-gate.ps1:82` `Expect` 已更新为 **21**。本轮未重跑破坏性 `--test-crash`，故结论是代码与脚本修复确认、非本轮强杀实测。`known-issues` KI-307 状态格已补说明。 |
| **排查 P2-2**：UI 巨型文件/函数无法维护（`FolderWindow.cpp` 3428 行、`Renderer.cpp` 3160 行、`RenderPass` 约 1900 行） | 经 `d990568` 与 `6a0cc19` 按职责拆分：`src/ui/FolderWindow.cpp` 现 **494** 行，窗口实现分到 `ui/FolderWindow/*.cpp`；`src/ui/Renderer.cpp` 现 **432** 行，绘制分到 `ui/Renderer/*.cpp`，原单个超长 `RenderPass` 拆为 `DrawExpanded`/`DrawPanelContainer` 等独立函数。剩余 `SettingsWindow.cpp`（1249 行）等中等文件不构成原巨型单函数问题。 |
| **排查 P1-1 / P2-18（默认构建带探针、发布只靠事后探测部分）** | `CMakeLists.txt:39` `MF_WITH_PROBES` 默认 `OFF`；`CMakePresets.json` 提供 `dev`（ON，`build/`）与 `release`（OFF，`build-slim/`）等预设；`check-build-modes.ps1` 在 `P5-review-20261223-1331.log` 验证 `probes=True/False` 行为分离，`package.ps1` 只取 `build-slim` 并实测拒绝 `--test-*`。测试钩子头文件残留另见 REV-12。 |
| **排查 P1-2（DDA 服务仍在 `RunApp` 启动、背板受 `capture_` 门控部分）** | `src/main.cpp` 已无 `CaptureService` 引用（旧 `RunApp` 启动抓屏线程已移除）；`Presentation.cpp` 背板读取已去掉 `if (capture_)` 门控（KI-230），D77 桌面快照独立生效。Legacy 方法/`--dcomp` 编译面与 D74 设计保留另见 REV-15。 |
| **排查 P1-3（README 61 KB 堆叠历史快照部分）** | 根 `README.md` 现为 58 行约 3 KB，只保留使用/构建/约束；历史快照已移至 `docs/README-history-20261223.md`。跟踪证据与 `.git` 体积残余见 REV-30。 |
| **旧 `current-status.md` 1–6（文件操作与退出/暂存文件保护）** | 菜单按 `targetId`/条目 ID 定位（如 `Messages.cpp` 右键先取 `itemId` 再传给 `InvokeMenuItem`）；复制中占位由 `placeholderId` 标识、按 ID 定稿不用下标（`DropCopyService.cpp:150-157`）；暂存文件用句柄 `FileDispositionInfo` 删除标记 + 非覆盖发布，只清理本任务临时文件；退出 `Stop(deadline)` 有界等待 + `CancelSynchronousIo`（`:214-237`）。本轮 drop 73/0、undo 60/0。 |
| **旧 `current-status.md` 12–13（窗口职责拆分与首页/进度文档分离）** | 复制任务在 `b5/DropCopyService.cpp`、配置提交与撤销备份在 `b5/ItemStorage.cpp`、撤销计划在 `b5/UndoStack.cpp`，窗口保留交互与调度（残余头文件依赖见 REV-14）；README 与历史归档已分离。 |

---

## 4. 复核后不列为缺陷 / 已接受的设计取舍（同样不在当前清单）

| 原报告编号 | 不列入当前问题清单的依据 |
|---|---|
| **排查 P3-2**：4 处 `catch (...)` 吞异常与 `static bool` 潜在竞争 | 逐处回查：3 处剩余 `static bool` 各自由单一线程访问（`main.cpp:283` 模态输入窗口类注册只在 UI 线程；`SingleInstance.cpp:38` 只在管道服务线程；`Presentation.cpp:162` 在 DComp 渲染调用链内），未找到跨线程写路径，原报告也只是“潜在”猜测。`catch (...)` 位于 JSON 解析兜底、条目模型边界与工作线程任务保护（`DropCopyService.cpp:208` 捕获后返回 false 且上层有失败提示），未发现吞掉已证实错误的实例。保留为代码阅读备注即可，不构成已证实缺陷。 |
| **代码审查 SEC-05**：vendored 第三方 JS/CSS 无 SRI | 报告原文已注明是 `file://` 本地样板下**刻意且已评估接受**的取舍（SRI 在 `file://` 会导致不加载），`third_party/*/PROVENANCE.md` 记录 SHA-256 兜底，危险 API 扫描无外联/动态执行，产品 C++ 也不链接这些脚本。维持接受风险。 |
| **代码审查 SEC-07**：`selftest-v2.ps1` 用 `-like "*$prof*"` 清进程 | `$prof` 由 `Join-Path $env:TEMP ('mf-check-' + [guid]...Substring(0,8))` 生成（`selftest-v2.ps1:50`），字符集只有十六进制与 `-`，不含 `*?[]` 通配符；按独立 profile 清理不影响用户常驻 Edge。原报告亦写明“当前安全”。 |
| **代码审查 SEC-08**：HTML 样板无 CSP | 样板只以本地 `file://` 运行、无远程脚本/外链网络请求（原报告已扫描确认），CSP 只在将来改为 HTTP 托管时才成为前置要求；当前无威胁面。 |
| **10-22 P3-4**：展开/收起实际时长随尺寸变化（333–418ms vs 标称 500ms） | 原报告已写明“这不是错误”。“按视觉残差 ≤1px 与速度判停、`dur` 作上限”是 D58 的产品动画口径（`src/ui/Animator.cpp:326-334`），与 ζ≈1 临界阻尼弹簧裁定一致；不应为凑固定毫秒破坏已确认的弹簧手感。 |

---

## 5. 历史报告 84 条编号与旧状态页对照索引

本表保证每条历史编号都有归宿（当前清单 `REV-xx`、已解决见 §3、非缺陷/取舍见 §4）。“已解决”指对应原问题本身；同原问题残余未收口的已放入 `REV-xx` 而不标全解决。

| 来源报告 | 原始编号逐项归宿 |
|---|---|
| `代码审查-性能与安全-v1.md`（14 条） | PF-01/02→REV-31；PF-03/04/05/06→REV-32；SEC-01/06→REV-32；SEC-02→已解决；SEC-03→REV-33；SEC-04→已解决；SEC-05/08→非缺陷/接受；SEC-07→非缺陷。 |
| `设计方案审查-R6-v1.md`（10 条） | R6-01→已解决；R6-02→已解决；R6-03→已解决；R6-04→已解决（人工 A9 复检在 REV-09）；R6-05→已解决；R6-06→已解决；R6-07→已解决；R6-08→REV-09；R6-09→已解决；R6-10→已解决（原报告未修缺陷本身在 REV-31~33）。 |
| `MacFolder-UI与动画审计-20261022-v1.md`（11 条） | P1-1→已解决；P1-2→已解决；P1-3→REV-03；P2-1→已解决；P2-2→REV-11；P2-3→已解决（透明区命中代价 REV-24）；P2-4→REV-17；P3-1→REV-21；P3-2→已解决；P3-3→REV-22；P3-4→非缺陷/取舍。 |
| `MacFolder-UI观感审计-20261207.md`（12 条） | A-1→已解决；A-2/A-3→REV-03；B-1→已解决；B-2→已解决；B-3→REV-22；B-4→REV-18；C-1→已解决；C-2→REV-20；C-3→REV-21；C-4→REV-23；C-5→REV-29。 |
| `MacFolder-排查与清理报告-20261220.md`（30 条） | P1-1→REV-12（默认 OFF 部分已解决）；P1-2→REV-15（启动 CaptureService 与背板门控已解决）；P1-3→REV-30（README 部分已解决）；P1-4/P1-5→已解决；P1-6→已解决（与 X-05 合并）；P1-7→REV-01/REV-10；P2-1→REV-13；P2-2→已解决（巨型文件拆分）；P2-3→REV-16；P2-4→REV-14；P2-5→REV-13/REV-15；P2-6→REV-05；P2-7→REV-06；P2-8→REV-04；P2-9→REV-07；P2-10→REV-18；P2-11→REV-08；P2-12/P2-13→REV-29；P2-14→REV-11；P2-15→REV-17；P2-16→REV-34；P2-17→REV-27；P2-18→REV-12/REV-16；P3-1→REV-28；P3-2→非缺陷；P3-3→REV-26；P3-4→REV-25；P3-5→REV-19。 |
| `MacFolder-补充审计-20261220.md`（7 条） | X-01→已解决；X-02→已解决；X-03→已解决；X-04→已解决；X-05→已解决；X-06→代码已解决（负向注入缺口在 REV-17）；X-07→代码已解决（负向注入缺口在 REV-17）。 |
| 旧 `current-status.md`（13 条组 + 5 待验收行） | 1–4→结构已解决（失败提示残余 REV-04）；5–6→已解决；7–8→文字投影与第 9 格角标代码已解决（真实壁纸对比度 REV-03）；9–11→启动/构建分离与 KI-307 代码已解决（强杀复测未重跑）；12→已解决（头文件耦合 REV-14）；13→已解决。待验收：A1/A4/A6/A9/A12/A18/网络断连/拔盘→REV-09；真实壁纸对比度→REV-03；“进一步拆分动画、窗口消息与菜单”暂缓→已在 REV-13/14/15 标注架构残余，不另立缺陷。 |

---

## 6. 文件保留与删除核查

- **本次删除文件：0 个。** 排查到的旧审查/审计报告全部满足以下至少一项，不满足“已确认全部解决、不再需要、且无引用”的删除前提：
  - 被 `README.md` / `docs/README.md` / `docs/known-issues.md` / `docs/MacFolder-优化清单-v2.md` / `docs/MacFolder-工作流程与批次计划-v8.md` / `docs/Windows桌面程序文件夹-设计-v6.md` 或其它报告显式链接（删了会产生断链）；
  - 自身仍含未解决项的原始复现/像素细节，或是已修项的负向证明与证据索引（如 R6 报告 §4 原始负向输出、12-07 审计的测量口径与 `tools/audit-*.py` 对应关系、补充审计的独立夹具说明）；
  - 其中 4 份（12-07 UI 观感审计、12-20 排查报告、12-20 文件状态记录、`current-status.md`）是**未跟踪文件**，删除后不能从 Git 恢复。
- **处理替代删除**：7 份历史审查/审计报告（含 12-20 文件状态记录）顶部均加了统一状态导引，明确其为历史快照并把当前结论指向本文；`12-20 文件状态记录` §B 与主报告不一致的旧快照状态已被明确标注为非现行。
- **`.designkit-history-delivery/`**：仍存在（外部 designkit 工具会话数据，非审查报告），继续保留不动，不在本次清理范围内删除。

## 7. 维护规则

- 代码/配置缺陷状态维护在 [known-issues.md](known-issues.md)（编号、复现条件、证据与状态）；本文维护跨报告汇总后的当前问题与验收待办。
- 状态流转沿用 `未解决 →（修复后待复检）待验证 → 已修复`；拍板延期的标 `暂缓` 并注明原因。只有核验通过的项才从 §2 移入 §3，并写明文件位置或门禁依据。
- 改完代码先跑与改动相关的门禁；全量 `run-gate.ps1` 前先注意它会强杀 `MacFolder.exe`，且当前须先处理 REV-01 与 REV-02 才能拿到可信全量结果。
