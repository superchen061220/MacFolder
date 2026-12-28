> **历史快照，归档于 2026-12-23。** 下文保留整理前的 README，各段进度、测试计数和路线只代表记录当时的情况。请从 [项目状态](current-status.md) 和 [使用说明](../README.md) 查看现行信息。

# MacFolder —— Windows 桌面「程序文件夹」（macOS 风格）

把一个「程序文件夹」放到 Windows 桌面上：常态是一个文件夹图标（像原生桌面图标一样**沉在窗口之下**），
**单击展开**成圆角网格，网格里**单击即启动**；支持**拖入 / 拖出 / 拖动排序**，位置与内容重启后保持不变。

> **🧭 2026-12-22 状态快照（补充审计第二部分 X-05 ~ X-07）**：`settings` **81 → 90**、`undo` **36 → 40**
> （`run-gate.ps1` 的 `Expect` 已同步），相关四支 `settings 90 / undo 40 / config 68 / app 69` 复跑全绿；
> 负向证明只在 X-05 成立（8 条如期红），X-06 / X-07 无确定性失败注入手段、未做负向证明。
> 详见 [known-issues §108](./known-issues.md)（KI-312 ~ KI-314）。
>
> **🧭 2026-12-20 状态快照（排查报告 P1 收口：行为缺陷三条 + 门禁计数对齐）**：门禁 **964 项 ALL GREEN**
> —— `widget 319 / render 181 / layout 80 / config 68 / app **69** / settings **81** / drop 42 / undo **29** /
> capture 34 / material 39 / crash 19 / crashdump 3`。
> **本轮修复（[排查与清理报告-20261220](./MacFolder-排查与清理报告-20261220.md) 的 P1-4 / P1-5 / P1-6 / P1-7）**：
> ① **P1-5**：`--config=<路径>` 夹具运行或配置损坏（只读降级态）时**不再触碰 HKCU Run** ——
> 修前夹具配置/默认配置的 `autostart=false` 会把用户**真实已启用**的开机自启项删掉，且全程无感；
> ② **P1-6**：`ApplySettingsChange` 不再丢弃 `Persist()` 返回值 —— 落盘失败时如实记 Error + 弹托盘气泡
> 「设置未能保存（重启后恢复原值）」，且**跳过外部副作用**（注册表 / 全局热键），不再无条件打印"已生效并落盘"；
> ③ **P1-4**：主文件夹 `hasItems=false` 时默认**空文件夹**（修前注入 9 条内置演示项，第 9 条是故意失效的
> `C:\no\such\target.exe`）；演示项改由 `--demo` 显式打开；
> ④ **P1-7**：`run-gate.ps1` 的 `settings Expect 77 → 81`（12-10 那轮加了 4 条断言却没同步，脚本每次都报
> COUNT-MISMATCH），README 计数由 956 → **964**（`app 65 → 69`、`settings 77 → 81`）。
> ⑤ **工具链**（附带修的阻塞项）：VS 更新到 **MSVC 14.52** 后，`FolderWindow.cpp` 在匿名命名空间里直接取
> private 静态成员 `WndProc` 的地址开始报 **C2248**，整个工程编不过（旧工具链 14.51 放过了这段非法访问）——
> 改为类内窄口 `FolderWindow::WndProcForRegister()`，`WndProc` 仍保持 private。
> ⚠ **未解决的已知抖动**：`test-crash` 的「A5 多数轮次子进程真的写过」在**连跑 12 支门禁**时掉到 9/16 报红
> （阈值 ≥12/16），单跑三次为 14/13/15 全绿 —— 首次写盘（600 项序列化 + `FlushFileBuffers`）在负载下超过
> 400ms 宽限，与本轮改动无关（该子进程走 `--save-loop`，不经过 `RunApp`）。是否加宽限待拍板。

> **🧭 2026-11-30 状态快照（B7b-4b 收口 + 单实例通道修复 + 三条 P2 + UI/动画三条）**：门禁 **956 项 ALL GREEN**
> —— `widget 319 / render **181** / layout 80 / config 68 / app **65** / settings **77** / drop 42 / undo **29** /
> capture 34 / material 39 / crash 19 / crashdump 3`。
> **本轮新增修复（按模块审查的结果，详见 [known-issues §103](./known-issues.md)）**：
> ① 设置面板 `EndDraw` 失败后**丢弃重建**渲染目标（原先只记日志就返回 ⇒ 之后永久停在最后一帧、
> 点击仍按旧布局生效；Renderer 早在 11-01 修过同款，设置面板漏改）；
> ② DPI 变化重建文本格式后**重新挂上"…"截断**（判据改为"当前格式指针是否已设 trimming"，
> 原先只看 `ellipsis` 对象在不在 ⇒ 跨显示器拖一次，长路径退化成硬截断）；
> ③ 撤销「移除引用」时**备份恢复失败不再整体放弃**（原先条目消失且文件没回来，日志却写着"条目仍会还原"）
> —— 现降级为 `NeedFile` 语义：条目照常回来、提示如实说"请重新拖入"。
> 门禁随之 `settings 75→77` / `undo 23→29`（`run-gate.ps1` 的 Expect 已同步）。
> ④ **UI/动画专项审查**（[known-issues §104](./known-issues.md)）：**空文件夹展开时**虚线框 +「空文件夹 / 把桌面上的
> 快捷方式拖进来」会先按终态面板坐标浮在桌面上（形变单趟把 `expandProgress` 硬写成 1.0 ⇒ 空态闸门恒真）——
> 已加 `!morphHere` 并补"翻 `empty` 后逐字节相同"断言（破坏验证差异 1576px）；设置面板拖滑块**逐帧落盘**
> （KI-284 只修了首末两端，`WM_MOUSEMOVE` 仍走默认 `commit=true`；原断言恰好传了 `commit=false` 而假绿）——
> 不变量已收进 `SetValue`；D72 重组缓存位图**跨 RT 复用**（尺寸/DPI 变化后整段动画画不出玻璃）—— 随 RT 重建一并作废。
> 另登记 KI-298（KI-290 固定画布「透明区吃点击」，收起期那一击被无反馈吞掉，已知代价不改）。门禁随之 `render 179→181`。
> **B7b-4b 证据已出**：`docs/evidence/B7b4-matrix-20261130/` 六张图（浅/深 × 3 网格，125% 档）
> + 规格对照表；复现脚本 `tools/b7b4-matrix.py`。结论 = **字号/行高不改**（11/14 DIP 与 UI-v8 一致；
> 内边距/格距/行数与文档的差异全部来自 D32/D33/D36）。**150%/200% 两档未拍**（单屏固定 125%）。
> 顺带修掉 **KI-291**（P1，2026-11-01 引入）：`CreateNamedPipeW` 带 `PIPE_REJECT_REMOTE_CLIENTS`
> 在本机返回 `ERROR_INVALID_PARAMETER(87)` ⇒ **单实例指令通道从未建立**（第二个实例的
> show/hide/newfolder/settings/quit 全部静默丢失）。现改为"只在 87 时去掉该标志重试"，并新增
> `--test-app` 断言（64→65，含门禁 0：删回落 ⇒ exit=2）。详见 [known-issues §101](./known-issues.md)。
> **同日 B8 第一刀**：`tools/package.ps1` / `install.ps1` / `uninstall.ps1` 交付并实跑 ——
> 产出 `dist\MacFolder-0.1.0.0-win64.zip`（720 KB，zip 348 KB，SHA256 `DD94C6F9…0DD1B`），卸载支持
> `-RemoveData`（默认保留数据）、删自启、只删含 `MacFolder.exe` 的目录；A10 从"无法验收"变为可执行。
> 18 条生效验收的逐条状态见 [B8-验收清单](./B8-验收清单-20261130.md)（自动 10 / 部分 2 / 待人工-环境 4）。
> **下面 11-01 及更早的快照块是历史记录，数字不再代表当前状态。**

> **🧭 2026-11-01 状态快照（审查轮：跨页错位 · 设置面板误改写 · 默认路径健壮性）**：门禁 **945 项 ALL GREEN**
> —— `render 179 / widget 319 / layout 80 / config 68 / app 64 / crash 19 / crashdump 3 / settings 75 /
> drop 42 / undo 23 / material 39 / capture 34`。本轮修复（详见 [known-issues §98](./known-issues.md)）：
> **KI-276** 第 2 页起"格号 → 条目下标"按 `itemsOnPage`（本页条目数）换算，而容量应为 `perPage`（cols×rows）
> ⇒ 点开/菜单/拖入/排序在第 2 页全部错位（第 1 页两者相等，既有断言看不见）；
> **KI-277** 设置面板点行内标签会把滑块写成 0 并**立即落盘**，且 `Hide()` 不清 `draggingRow_`
> ⇒ 下次打开鼠标划过即改设置（已补 `WM_CAPTURECHANGED` 与两条断言）；
> **KI-278** `--dcomp` 的 GPU 玻璃把 `screenRect` 尺寸当缓冲尺寸（宿主快照降过半分辨率）⇒ 堆越界读；
> **KI-279** 撤销"拖出（复制）"在落点未知时只产生与事实相反的提示并消耗记录 ⇒ 不再压栈；
> **KI-280** 默认路径健壮性：`EndDraw` 失败不重建 RT / `DpiForWindow` 返回 0 未防 / 模态框吞 `WM_QUIT` /
> 托盘创建失败静默 / 新建文件夹可能落在屏幕外 / 命名管道未拒绝远程客户端。
> **第二轮（§98.7）**：命令行分词支持 `--k="a b"`、热键 F 键严格解析（拒 `F1xyz` / 重复修饰键）、
> 图标缓存加 512 上限、桌面宿主快照**单次抓取**（原一次刷新抓两遍整屏）、滑块**松手才落盘**（原来每个整数变化写一次盘）；
> 另补应用清单 + VERSIONINFO（`assets/MacFolder.rc`，PerMonitorV2 / longPathAware）、**产品图标**
> （`assets/app.ico`，6 档 DIB，托盘不再用系统通用图标），并把 A5 强杀门禁的
> 起步宽限 90→400ms（原值在连跑 12 支时会让子进程没进写循环就被杀，误报"夹具空跑"）。
> **下面各"状态快照"块（10-30 / 10-28 / 10-25）是历史记录，数字不再代表当前状态。**

> **🧭 2026-10-30 状态快照（工具链轮：构建假绿 · 门禁覆盖 · 玻璃探针判据 · 崩溃可观测性）**：`run-gate` 现在**一次跑完 12 支**
> —— `render 170 / widget 316 / layout 80 / config 68 / app 57 / crash 19 / crashdump 3 / settings 71 / drop 38 / undo 23 /
> material 39 / capture 34` = **918 项**，外加 4 支门禁 0 对照组，**ALL GREEN**
> （`exe sha256=86967C69…`，证据 `docs/evidence/ANIM-scale-gate-a3final-20261030-1800.log`）。三条修复：
> **KI-256** 构建脚本加"工具链烟测"（此前 `vcvars` 静默失效时，无改动会打印 `[OK] build succeeded`，
> 改一行则 `C1083`）；构建入口已合并为单一 `tools/build-b1.cmd`（自动 vcvars → 失败回退 vswhere 探测，
> 不依赖 `reg.exe`；`slim` 参数出瘦身版）；
> **KI-257** 门禁补齐此前没有一键入口的 6 支，并给每支钉死断言条数（少一条即红）；
> **KI-258** 玻璃探针的色散/亮度判据改用合成背板（原判据在真实桌面上实测 1 与 4，随壁纸内容翻转）；
> **KI-263** 崩溃可观测性 —— `SetUnhandledExceptionFilter + MiniDumpWriteDump` 落 `%LOCALAPPDATA%\MacFolder\crash\`
> （保留最近 3 份，启动时清理），并新增 `--test-crashdump` 三条断言守护（含门禁 0 双向证明）。
> 详见 [known-issues §88](./known-issues.md)。**下面两个快照块（10-28 / 10-25）是历史记录，数字不再代表当前状态。**
> **同日第二轮（§89）**：门禁加**二进制新鲜度闸门**（源码比 exe 新就 `exit=3` 拒绝跑，防止拿旧二进制给绿灯）；> 另登记 **KI-260**（设置面板缺 `WM_DPICHANGED` ⇒ 跨不同缩放显示器拖动不重排）、
> **KI-261**（全仓无 `WM_DISPLAYCHANGE` ⇒ 插拔显示器不主动 clamp）、**KI-262**（气泡窗 memcpy 的隐式尺寸契约）。
> 本轮同时留下负向证据：静置 60s 句柄 312→313→312、私有内存恒 10MB（**无泄漏**）。
> **同日第三轮（§90/§91）**：**KI-263** 崩溃 minidump（`%LOCALAPPDATA%\MacFolder\crash\`，保留 3 份）
> + `--test-crashdump` 三条断言；**KI-265** 日志治理 —— 夹具日志改写到 `%TEMP%\MacFolder-logs`
> （原先每跑一次门禁就在 `%APPDATA%` 留一个 `-p<pid>.log`，实测累积 **841 个 / 180MB**），
> 并加 24MB / 40 个 / 7 天三条回收阈值（当天那份豁免）。
> ⚠ 附带副作用：现有 841 个历史日志会在**下次启动产品时**被清到 40 个 / 24MB。
> **同日第四轮（§92，UI 审查）**：**KI-266** 空文件夹的收起态此前是**一块空玻璃**（桌面实拍确认，
> 新建文件夹天然是空的 ⇒ 这是最常见的首次体验），现补 9 个九宫格空位 + `--test-render` 接线断言
> （render 170→**179**）；**KI-267** 门禁 0 的 `ExpectRed` 会把**崩溃**当成"预期红"（本轮实测
> `b5-test-drop-break` 以 0xC0000005 退出却报 GREEN），已改为要求 `exit=2`。
> 另如实记录一次自引入崩溃（`impl_` 未判空 ⇒ 5 支 UI 门禁全 AV）与三条上轮结论的**撤回**。
> **同日第五轮（§93，配置健壮性）**：六种畸形配置（目录 / 10MB 乱码 / 只读 / `id=../../evil` /
> 万条目 / 5000 层嵌套）端到端**全部不崩**，且四条拒绝路径都返回 false（不覆盖原文件）；
> 但发现配置损坏时用户**毫不知情**（只读降级态，改什么都不保存）⇒ **KI-269** 已加托盘气泡告知。

> **🧭 2026-10-28 状态快照（B7b 收尾：3b/3c 气泡 + 4a 外投影 + A4 工作集）**：门禁 **11 支 / 915 项全绿** —— `render 170 / widget 316 / layout 80 / config 68 / app 57 / crash 19 / settings 71 / drop 38 / undo 23 / material 39 / capture 34`（fail=0；`--test-layout-break` exit=2）；缺陷上界 **KI-255**（新增 §87），决策仍 **D1–D32 + D60–D77**。本轮修 **P0×3**（撤销「拖出」后条目 `missing` 陈旧且外观健康 · 图标解码失败**无负缓存**导致每帧重解码 + 每帧 `fflush` · 宿主快照服务**持锁**做裁剪+模糊 ⇒ UI 阻塞）与 **P1×6**（`Item::trackExe` 无写入点 ⇒ 每 2s 重解析全部 `.lnk`；`Undo` 的 `default:` 分支会用空表覆盖并落盘；抓帧回调 `Unsubscribe` 不等在途；`BlurBox3` 每次白分配 6.4MB；拖入插入位无渲染消费方 等），并把玻璃合成的**逐像素三角函数重算**提到循环外（**出图与改动前逐字节相同**，21 张 PNG 聚合 md5 一致）。另修 **KI-231①**：展开动画那 500ms 里点条目**什么都不发生**（`HitTestPart` 动画期只认 Panel）⇒ 改为按终态几何排队、动画落定那一帧执行（新增纯函数 `LayoutEngine::CellIndexAtPoint` + 17 条断言）。详见 [known-issues §85/§86](./known-issues.md)。<br>**本轮（同日第二轮）**：**B7b-3b/3c** 自绘分层气泡（名称截断 tooltip + 启动成功/失败反馈，此前**一行实现都没有**）+ **B7b-4a** 外投影（窗口四周留 12 DIP，投影 = 7 层圆角描边，**整条落在容器外**；代价是那圈会吃鼠标）+ **A4 工作集归因修正**（原来说的"图标 10.9MB"是错的，真正大头是**每窗口一份 8.8MB 全屏快照**：已降到半分辨率并进程内共享；收起 42.2MB / 展开 56.5MB / **私有 18–20MB** ⇒ 建议 A4 改按私有工作集判定，**需拍板**）。详见 [known-issues §87](./known-issues.md)。
>
> **🧭 2026-10-25 方向同步**：**维持 Win32**（**D76**）——用户决定「**不换了，就用win32**」，**D75 的 WinUI 3 迁移撤回**；产品继续 **Win32 + D2D + ULW**，D74 不变。WinUI 3 探针/预览只作历史、不进入产品；UI 回到 **Win32 内**考虑。见 [项目同步](./项目同步-20261025-WinUI3.md) / [WinUI 3 探针（历史）](../design/winui-acrylic-spike/README.md)。
>
> **🧹 当前状态快照（2026-10-25 审查修复轮，产品仍为 Win32）**：门禁 **11 支全绿** —— `widget 288 / render 149 / layout 68 / settings 71 / capture 34 / material 39 / config 68 / app 57 / crash 19 / drop 38 / undo 23`（合计 **854，fail=0**）；全量重建 **0 warning / 0 error**；缺陷号上界 **KI-228**、决策 **D1–D32 + D60–D76**。**D74（用户明确要求）**：任何截图/屏幕录制/远程桌面都必须能看到本程序 —— 已移除全部 `WDA_EXCLUDEFROMCAPTURE`；代价是产品停止读屏背板（玻璃走 `hasBg=false` 的透明体），因为“拍到窗口”与“抓窗口背后的桌面”在 Win32 上互斥。本轮另修复 P1 拖入串窗/占位漂移/线程生命周期、多文件夹桥、配置/JSON/路径安全、OleDrop 越界、GDI/句柄/图标/撤销备份泄漏等，详见 [known-issues §81](./known-issues.md) 与 [docs 索引](./README.md)。

> **当前状态（本段已同步到 2026-10-16 · D55）**：**B0 / B1 / B2′ / B4 / B4i 已完成**（B1 / B2′ / B4 各含独立复检轮；**B4i 于 2026-10-15 完成，A25 ①②③④⑤ 实测**），增量轮 **B4j / B4k** 亦已完成（D22 / D23 · KI-095…KI-101，2026-10-15 复检 KI-102）；**B7c（展开动画帧率 / 流畅性）是一条由用户上报驱动的长链 —— D24 → D54 逐轮修复**（[known-issues](./known-issues.md) §23–§48 · KI-103…KI-175），最新一轮是 **D54：发帧节拍从 `WM_TIMER` 交给 vsync（KI-173，并结案 KI-167）** —— 门禁 **237/90/68** 全绿、抖动率 **0/86 · 0/63 = 0%**；**D55（2026-10-16）是一次完整独立复检**（结论见下）。**仍未完成**：**B7a-1 / B7a-2 / B7b / B8**（**B6 与 B6b 已于 2026-10-21 完成**；**B5 已于 2026-10-17 完成**，10-18 修 KI-186：真实拖放的 OLE 初始化，见下方 B5 段）；**B7c 的四项「每帧分配」优化已于 2026-10-20 全部处置** —— 工作 **2.7→2.2ms**、渲染 **1.9→1.4ms**、提交 **0.33→0.24ms**，而**帧数不变（48.8）**：再次实测确认瓶颈是 **vsync 等待（6.2ms）**、不是计算量，故「B7c 宣告收尾」仍需你裁决（继续提帧率属架构级改动）；本轮同时登记 **KI-188…KI-191**（含 2 条门禁 0 实测**未守**的覆盖缺口，如实登记未粉饰），见 [known-issues §54](./known-issues.md) 与 [B7c 报告](./evidence/B7c-hotspots-report-20261020-1245.md)。逐项见 [优化清单 §3](./MacFolder-优化清单-v2.md)；
> **🔁 当前进度（2026-10-22 · iOS 文件夹玻璃已启用）**：门禁 **`--test-widget` 260 / `--test-render` 122 / `--test-layout` 68 / `--test-settings` 57 / `--test-capture` 30 / `--test-material` 39，失败 0**；`--test-material-break` 与 `--test-render-break` 均 **exit=2**。**C 段交付**：Snell 折射位移 + 色散 + 设置滑块；**D62** 起面板改用 **liquid-gl 宽折射带 + squircle + 方向性边光 + 内阴影**（浅色清透，**不动面板外背景**）；580×492 全链 p50 **7.29–8.85ms**；真机日志「折射场已启用」。
> 动画链最新三轮 —— **D57**（点火改自投消息 `WM_APP+11` + `AnchorClockToNow` 时钟锚定）· **D58**（视觉位移判停：每帧 ≤0.12px 且剩余 ≤1px，`dur` 降为上限；展开 **500→421~437ms**、收起 **360→328ms**）·
> **D59**（**亚像素内容几何**：窗口仍整数、内容按精确小数缩放/平移 ⇒ 消掉末段"隔 1~3 帧跳 1px"的整数台阶）。
> 同日修复 **KI-193**（反向接续）/ **KI-194**（动画期命中守卫）/ **KI-195**（弹簧口径写进文档）/ **KI-196**（末段整数台阶）；
> **仍未完成**：**B7b / B8**（**B6 / B6b / B7a-1 / B7a-2 已完成**，见下方各段）；缺陷号上界 **KI-210**（[known-issues §64](./known-issues.md)）；
> 动画遗留剩三条（翻页首帧 `alpha=0` 闪 / 非方形端点首帧跳 ~40px / 逐帧重建呈现链），见 [known-issues §56.1](./known-issues.md)。

> ✅ **B6 · 持久化与多文件夹已完成（2026-10-21）** —— **schema 2 全量**：`settings` 全字段（设计-v6 §7.1.1，非法值回落并把原值写日志）+ 多文件夹 `folders[]` + **`schema 1→2` 迁移**（先备份 `folders.json.bak-v1`；KI-032/038/039 三条老账同时闭合）；原子写改 `ReplaceFileW`，旧版本留 `folders.json.bak`。
> 进程层：**每个文件夹一条挂件窗口**（位置/条目各自落盘）· 托盘 **6 项**（显示全部 / 隐藏全部 / 新建文件夹 / 设置 / 关于 / 退出）· 面板右键 **7 项**（展开收起 / 新建程序文件夹 / 重命名 / 排序方式 / 打开数据文件夹 / 设置 / 退出）· 命名管道指令 `show/hide/toggle/newfolder/settings/about/quit` · **F1 全局热键**（`RegisterHotKey`，冲突时提示改键，不静默失败）· **自启默认关**（HKCU Run；`--autostart=on|off` 是唯一的显式同意入口）。
> 门禁（全量重建后实跑）：`--test-config` **47/0** · `--test-app` **57/0** · `--test-crash` **19/0**（A5：真实子进程强杀 16 次，配置零损坏）· 既有 **260/94/68/32/23** 全绿；三支 `--*-break` 均 **exit=2 且报红**。
> **A4 初测（两工况）**：CPU **0.00%**（通过）· 工作集 **42.36MB（收起）/ 45.09MB（展开）> 40MB 预算** —— 如实登记 **KI-198**（对照实测：0 项 32.49MB、90 项 43.36MB ⇒ 图标位图约 **10.9MB**），收敛指派 **B7a-1/B7a-2**，A4 复测 = B8。
> 另登记 **KI-197**（`settings.expand` 在 D29 删除"展开方向"后无消费方 —— **已按 D60 删除该字段结案**）、**KI-199**（D59 接线段夹具计时依存，已修夹具非产品）、**KI-200**（托盘/面板「设置」当前弹提示框，面板本体归 **B6b**）。
> 🔍 **B6 独立复检（2026-10-21，同日）**：全清重建 **0 warning / 0 error**；六处定向破坏里 4 处按指定断言报红，另 2 处暴露真问题 —— **KI-201**（A5 对"非原子写"几乎不敏感：初版 3/3 漏报 → 夹具改为"杀点与写完解耦 + 600 项放大写窗口 + 16 轮"后 2/3 报红，残余风险如实登记）、**KI-203**（门禁 0 自己假绿：`SetEndOfFile` 截断静默失败 → 改成写非法 JSON）。并补了 **KI-202** 的接线层门禁（多文件夹两个窗口互不串味，`--test-app` 51→57）。详见 [known-issues §60](./known-issues.md)。
> ✅ **B6b · 设置面板已完成（2026-10-21，施工 + 收尾）** —— `SettingsWindow`：**三组九行**（外观/行为/数据；导出/导入按 F12 不渲染）、自绘控件（**不上一材质**）、396 DIP 宽 + 96/144dpi 等比 + 四边 clamp + Esc；**三入口共用同一个窗口**（托盘「设置」/ 面板右键「设置」/ 收起态图标右键 → 面板菜单同源，收起态右键改为出面板菜单）；**改即落盘**（`SaveAtomic`，同值不写），热键改动立即重新注册（冲突弹气泡）、自启写 HKCU Run。
> 门禁 `--test-settings` **57/0**、`--test-settings-break` **exit=2**；新增 2 条接线层断言并做破坏验证（删 `case kPanelMenuSettings` ⇒ 报红 → 还原 + 重编 ⇒ 回绿）；门禁 #1 全清重建 **0 warning / 0 error**（46 步）。**KI-084 / KI-200 闭合**；A4 两工况复测 CPU **0.00% / 0.00%**、工作集 **33.62 / 43.39MB**（展开仍超 40 ⇒ KI-198 继续挂）。**尾巴 = KI-204**：托盘项 → 开窗那一跳仍无运行时断言（转参与点 4 人工试用；可测 launcher 视 B7b/B8），A18 浅/深 × 四边 clamp 截图转 B7b（主题此前无消费方）。
> ✅ **B7a-1 · 抓帧常驻化已完成（2026-10-21）** —— 新增 `src/capture/CaptureService.{h,cpp}`：每 `IDXGIOutput` 一个 duplication + 专用工作线程 + 订阅区域并集 + 双缓冲 BGRA + **脏区过滤**（无交集不拷）+ HDR/SDR 逐帧分支 + `Suspend/Resume`（全屏 / Win+D）+ `ACCESS_LOST` 重建 + 跨屏拆分纯函数；**无订阅者时释放 duplication**（隐私红线：只按包围盒、不落盘、≤30fps）。
> **S1 成本拆分裁定 CPU 回读路线**：580×492 的 `CopySubresourceRegion` ≈0ms、`Map` p95 **0.16–0.22ms**（B1 的 17.1ms 其实是"等桌面变化"混进计时）⇒ B7a-2 不必换 GPU 链路。
> 门禁 `--test-capture` **27/0**、`--test-capture-break` **exit=2**（门禁 0）；回归 **260/94/68/47/57/19/57/32/23/27** 全绿；长时采样 CPU **3.27%（活跃 30fps）/ 0.00%（空闲）**、WS 峰值 41.61MB。
> **尾巴（如实登记）**：① 服务**未接进 App 生命周期**、每挂件窗的 `WDA_EXCLUDEFROMCAPTURE` 留到 B7a-2；② 真实多屏 / 真实 `ACCESS_LOST` 未制造（本机单屏）；③ **"静止零帧"受动态壁纸 `wallpaperservice32` 影响不可判定 → KI-206**；④ 设计-v6 §7 缺 `CaptureService` 模块条目 → **KI-205**（随 B7a-2 设计修订补）。计划与实测见 [B7a1-计划](./B7a1-计划-抓帧常驻化-20261021.md) / [known-issues §62](./known-issues.md)。
> ✅ **B7a-2 · 材质链 A 段已完成（2026-10-21）** —— 抓帧服务接进 App 生命周期（无订阅者时 0.00% 空闲）；每个挂件窗与设置窗设 `WDA_EXCLUDEFROMCAPTURE`，**分层窗实测有效**（品红 9216 → 0）；保底材质 = 顶缘内高光 + 镜面渐变边（`--glass-hi` / `specularSlope 0.80`）。
> 门禁 `--test-render` **100/0**（+6 条顶缘高光断言，破坏模式 6 条报红）、`--test-capture` **30/0**（+2 条分层窗 + 1 条 WDA 子窗口边界）；十支全绿；冒烟启动→管道 `quit`→ exit 0。**B 段（背板接入）/ C 段（折射位移 + σ 标定）未做**，实现口径拟从 D2D 效果链改为等价 CPU 实现（**KI-207 待你点头**）；另登记 **KI-208**（`--test-render-break` 只能作第二参数，误用会静默启动主程序）。详见 [known-issues §63](./known-issues.md) 与 [B7a2-计划](./B7a2-计划-材质链-20261021.md)。
> ✅ **B7a-2 · B 段已完成（2026-10-22，用户「按你推荐的方案做」）** —— 新增 **CPU 材质链** `src/ui/Material.{h,cpp}`（三趟 box 近似高斯 / luma 保持饱和 / 圆角距离 / `PrepareBackdrop`）；`RenderInput::backdrop` 进渲染器（容器内先画背板、layer+圆角裁剪、再叠 tint/高光）；`FolderWindow` 按**行程包围盒**订阅抓帧、抓帧线程做材质、`WM_APP+12` 回 UI 重绘；并实现**帧泵**（桌面静止时 duplication 不送帧 ⇒ 在离订阅区最远的角落显示 4×4 小窗再销毁，逼出首帧）。
> 实测：`--test-material` **13/0**（580×492 的 blur+saturate p50 **6.99ms**）、`--test-render` **106/0**（背板中心 `22,22,23 → 205,22,206`、四角仍透明）、`--test-material-break` exit=2；十一支 **260/107/68/47/57/19/57/32/23/30/13** 全绿；`--expand-all` 冒烟日志 `背板订阅 321×321` → `帧泵` → `首帧背板 321×321`。**KI-207 结案（CPU 实现）**。**2026-10-22 复检**：修「背板在形变期跟着容器缩放」（改为屏幕对齐 + 新增断言 29=29）与「背板晚到」（保留上一帧复用）；WDA 对子窗口返回 FALSE（API 只支持顶层，产品未走 SetParent 故不受影响）。
> ✅ **B7a-2 · C 段已完成（2026-10-22）** —— **折射位移**：Snell 128 采样（convexSquircle）→ 圆角 SDF 向内铺开 → 双线性采样；**色散** R/B ±6%；有效位移按 `feDisplacementMap` 语义标定为 **0.5×1D 表**（soft 上限 ≈36.2px）。位移场**按抓帧实际区域惰性构建**（请求 321×321 被桌面裁成 303×298，预建会永远退回只模糊）。**设置「折射强度」从此真正生效**（`GlassParamsForStrength`：n=1.20+0.60s、bezel=8+20s；正展开时改即重订阅）。开源来源/许可证见 [调研 v1](./液态玻璃开源实现调研-v1.md) 与 `third_party/liquid-glass/PROVENANCE.md` §7；**D61** 已取消产品端零依赖限制。
> 实测：`--test-material` **32/0**（位移场方向/对称/零位移/色散/偏移/强度映射；580×492 全链 p50 **7.29–7.57ms**）、`--test-render` **116/0**（边缘带 41–48% 像素被搬动、中心 0；before/after + 4× 边缘图）；十一支 **260/116/68/47/57/19/57/32/23/30/32** 全绿；`--test-material-break`/`--test-render-break` 均 exit=2。真机 `--dump-widget` 出图 + 日志「折射场已启用」。
> ✅ **iOS 文件夹玻璃已启用（2026-10-22 · D62）** —— 采用社区实现 **`liquid-gl@3.0.0`（MIT，© NaughtyDuk）** 的片元着色器数学：宽平滑折射带 + `edge^10·bevelDepth` 锐边 + 中心屏蔽；配合**连续圆角（squircle）· 方向性边光 · 底缘内阴影 · 轻外投影**，玻璃体保持**浅色清透**（不做控制中心深色）。`BuildGlassFieldSmooth` + `GlassStyle::AppleFolder` 已接进 `FolderWindow`；**不压暗、不模糊面板外背景**（用户明确取舍，D62）。material **39/0**、render **122/0**、widget **260/0**；十一支全绿。受控 A/B：`docs/evidence/B7a2C-parity-20261022/`；来源/哈希 `third_party/liquid-gl/PROVENANCE.md`；契约 [UI v9 增量](./MacFolder-UI样式与交互-v9-苹果文件夹玻璃.md)。**2026-10-22 修复 KI-212/213**：收起态**预热一次**背板（首次展开不再"先灰后跳"）；收起块与展开面板共用同一背板 / tint / 方向性边光 / squircle，材质统一。
> 下一步：**B7b**（主题/阴影等其余观感）；**KI-211 已结案**（只对齐面板玻璃，不追求整屏）。证据 `docs/evidence/B7a2C-*`；A 段 `B7a2A-*`；B 段 `B7a2B-*`；B7a-1 `B7a1-*`；B6b `B6b-gates-20261021-2208.log`；B6 `B6-gates-20261021.log`。
> [decisions-v3.md](./decisions-v3.md) **D1–D32 + D60/D61/D62** 全部有结论，[功能增量建议-v2](./MacFolder-功能增量建议-v2.md) F1–F20 已逐条定论（采纳 7 / 缓议 13）；
> **产品代码已开始编写**：`MacFolder.exe` 可构建运行（C++20 `/W4` 零警告），含 common/app/ui/config 模块骨架 + 托盘 + 单实例 + 位置持久化；
> **四支探针结论**：L1 桌面层挂载 **PASS**（**含挂载后位置复原 `positionRestored=PASS`**）、桌面复制 **PASS**（自反馈排除已验证）、
> D2D 效果链三尺寸 **有余量**、DWM backdrop **判定不可复现（不是稳定结论，见下）**；
> 门禁工具已落地并实测（回归全绿 + 门禁 0 ×2 = PROOF PASS + **B1 自检夹具含退出码断言与负向证明**）。
>
> ⚠ **B1 复检（2026-10-12）作废/更正了三条原始结论**：① 「正常关闭」实为 **`0xC0000409` 崩溃退出**（已修，退出码现为 0）；
> ② **挂载到桌面层会把窗口搬到 (0,0)**，位置复原此前从未被验证（已修，探针新增 `A2b`/`positionRestored`）；
> ③ **dwm-backdrop 探针判定不可复现**（同机连跑 6 次得 4×未判定 / 2×两种层级都有差异），
> 故「backdrop 不生效」及其归因**仍是【推断】**，不得当实测结论引用。
> 详见 [known-issues §10](./known-issues.md) KI-049…KI-054 与证据 [B1-RECHECK-defects](./evidence/B1-RECHECK-defects-20261012-1914.log) / [B1-RECHECK-fixes](./evidence/B1-RECHECK-fixes-20261012-1915.log)。
>
> 🔍 **D55 完整独立复检（2026-10-16 · 用户选定 A 档）**：上一次独立复检自述覆盖 6 个提交、**git 事实是 14 个** ⇒
> **33 个产品提交从未被独立复检**（10-15 的 19 个 + 10-16 的 25 个中扣掉已覆盖的）。本轮四段式结论：
> 控制组 **237/90/68 全绿**、**5 个破坏点如期被指定断言抓到**、**2 个真实覆盖缺口** ——
> **KI-177**（`morphContainerAsPanel` 只作用于两趟路径、**产品路径不可达**，KI-121 那条断言采样全在单趟路径 ⇒ 该缺陷可被完整重新引入而门禁全绿）、
> **KI-179**（D54 顺带修的 `WM_PAINT` 中途重绘**无任何断言**），另有 **KI-176**（门禁 #1「`/W4` 无新增警告」长期未复核：
> 全量重建 **19 条 warning**、其中产品代码 4 条，归因 `dd109df`）、**KI-178**（夹具落盘帧跨运行不稳定）。
> 报告：[D55-recheck-report](./evidence/D55-recheck-report-20261016.md) · 登记：[known-issues §49](./known-issues.md)。
> ✅ **B5 · 拖放与排序（M3b）已完成（2026-10-17 · 含自动独立复检）** —— 用户选定「按卡做全量」、撤销语义按**设计-v6 §7.9.1**：
> **① 条目持久化**：`ConfigStore` 补 `items[]`（`path/order/display/icon`）；关键口径是「**未配置 ≠ 空配置**」——
> 老配置不会被凭空写出空数组（否则一次位置保存就让面板变空）。
> **② 拖入**（`IDropTarget`）：`.exe` 建条目不复制、`.lnk/.url/文档` 复制进 `owned`、文件夹按 §7.9 忽略；
> **先出占位条目再后台复制**（A2 的 ≤300ms，实测 **9ms**）。
> **③ 拖出**（`IDataObject`+`DoDragDrop`）：**只认目标回报的 effect**（§7.9.1 第 1 条，不得按意图推断）；非 owned 条目只允许复制（绝不搬走系统文件）。
> **④ 内部排序**：鼠标捕获 + 落点缝隙（不走 OLE，§7.9），松手即落盘。
> **⑤ 条目菜单 6 项**：与设计-v6 §3 冻结清单逐项逐序一致；「移除引用」连带删 `owned` 副本并**可撤销恢复**。
> **⑥ 撤销 Ctrl+Z**（D17 会话内）：排序 / 重命名 / 移除引用 / 拖出四类，**还原前先查 `destPath` 是否存在**（§7.9.1 第 2 条）。
>
> 验收：**A2** 拖入 ≤300ms 且落盘 · **A11** 排序 50 次零丢失且每次落盘顺序 == 界面顺序 · **A14** 连续 3 次破坏性操作逐步还原 + 落盘正确（含 §7.9.1 三条边界用例）· **A15** 菜单与失效清理落盘 · 顺带闭环 **A7「是否移除」**。
> 门禁：**236 / 90 / 68 / 32 / 23 全绿**，`--test-drop-break` / `--test-undo-break` **如期报红**（已并入 `tools/recheck/run-gate.ps1`）。
> 复检：**破坏点覆盖 6/6 全抓 + 还原回绿（PROOF PASS）**；独立夹具 **27/27**（真 `IDataObject→IDropTarget`、真磁盘配置、保存幂等）。
> 施工中修掉的 5 个缺陷（[known-issues §51](./known-issues.md)）：**KI-181（P0）** 夹具曾写坏真实配置 · **KI-182（P1）** `COINIT_DISABLE_OLE1DDE` 让 OLE 拖放默认不可用 · **KI-183（P1）** 撤销恢复不了 `owned` 副本 · **KI-184（P1）** 键盘启动回归（既有门禁抓到的）· **KI-185（P2）** 探针三处。
> ⚠ **真实人工拖放（2026-10-18 更新）**：10-18 凌晨的试用暴露了 **KI-186** —— 真实启动路径只做 `CoInitializeEx`、缺 `OleInitialize`，
> `RegisterDragDrop` 每次都返回 `0x8007000E`（**拖入/拖出在真机上从第一天就是死的**；门禁全绿是因为 `--test-drop` 探针自己初始化了 OLE）。
> **已修**（`src/common/Com.h`）：改用 `OleInitialize` + 探针不再自行初始化 + 新增判别性断言；门禁 **236/90/68/32/23 回绿**，
> 门禁 0 双向证明 **PROOF PASS**（[known-issues §52](./known-issues.md)）。「从面板拖到桌面」这一手势**仍需你试一次**（启动路径的注册已实测成功，见 `docs/evidence/KI186-real-launch-*`）。
>
> ✅ **同步状态（2026-10-16 · D55 同步轮）**：本状态行正文已按 **D24–D55** 重写（改前停在 2026-10-15 的 D32 前后）；
> D33–D54 的逐轮记录见 [known-issues §34–§48](./known-issues.md)，优化清单对 D24–D55 的逐轮入账见 [优化清单 §2.7](./MacFolder-优化清单-v2.md)。
> **仍未同步的滞后面（2026-10-18 已同步；2026-10-20 / 2026-10-21 再复核）**：下方「设计文档」清单里 known-issues 的范围（现为 KI-001…**KI-208**）、优化清单的计数（改为逐条勾选口径）、UI 现行版（现为 v8）均已改齐。
>
> ✅ **D56 · D55 复检整改轮（2026-10-16）**：D55 报出的 3 项**在同一轮全部修掉**并各自通过**门禁 0 双向证明** ——
> **KI-176** 警告清零（**全清重建 `0 warning / 0 error`**，并新增常驻门禁 `tools/recheck/verify-build-warnings.ps1`）·
> **KI-177①** 把 `morphContainerAsPanel` / `morphSuppressContainer` / `morphSingleContent` 与**两趟重叠复合分支整体删除**
> （**画面逐字节不变 11/11**、接线仍有 5 条断言守护）· **KI-179** 补上「动画中途 `WM_PAINT` 按当前进度重绘」的断言。
> **断言数 `237 → 236`**（删 2 加 1）；证据 `docs/evidence/D56-{build-warnings,gate-proof}-*.log`，登记 [known-issues §50](./known-issues.md)。

| 项 | 值 |
|---|---|
| 项目根目录 | `C:\Users\19155\Desktop\MacFolder`（**刻意使用 ASCII 路径**：CMake/MSVC 对非 ASCII 路径易踩编码坑） |
| 选定路线 | 全新自研（不复制 GPL / 无许可证项目代码） |
| 技术栈 | C++20 / Win32 + Direct2D + DirectWrite + WIC |
| 构建 | CMake + Ninja（VS 18 自带，**零新装**） |
| 交付形态 | 免安装单文件 `MacFolder.exe`（可选安装器） |
| 许可证 | **MIT**（根 [LICENSE](../LICENSE) 已提交，全文完整；权利主体沿用 `MacFolder <macfolder@local>`，见 [KI-022](./known-issues.md)；第三方库 MIT 见 `third_party/liquid-glass/LICENSE`） |
| 下一步 | **B5 已完成（2026-10-17，含自动独立复检）** → 按批次计划 v8 走 **B6（持久化与多文件夹）→ B6b（设置面板）**；**2026-10-21 动画三轮已收口（D57/D58/D59）**：展开 421~437ms、收起 328ms、亚像素几何已上屏，门禁 **260/94/68** 全绿 ⇒ **可以回批次主线**。**B7c 已于 2026-10-21 宣告收尾**（卡内四项清空；帧数未涨的原因 = 瓶颈在 vsync 等待；唯一剩下的"工作与 vsync 重叠"已被 B7d 实测否证 ⇒ 继续提帧率属架构级改动，需另立批次）；收尾**不**关闭 KI-188/KI-189/KI-192 三条测量类欠账 |

## 设计文档

> 🧭 **先看 [docs/README.md](./README.md)（docs 索引）** —— 一页说清**哪份是现行、哪份是历史、各文件管什么、我该看哪份**。
> 下面是逐份清单。

- [Windows桌面程序文件夹-设计-v6.md](./Windows桌面程序文件夹-设计-v6.md) —— **技术设计（当前，已定稿）**：目标/非目标、
  **验收标准 A1–A15 + A18 + A24 + A25**（生效编号；作废编号见下）、交互与视觉规格（**含修饰键矩阵 / 拖入处置 / 翻页交互 / 边缘避让矩阵 / 右键菜单清单冻结 / v6 拖动落点网格吸附**）、
  架构与模块设计（**v5 新增 §7.11 `SettingsWindow`**；**v6 新增 §7.7 桌面网格吸附规则**）、**ConfigStore schema 2（每显示器 `positions` 映射 + 全局 `settings` 全字段表）**、
  **桌面层 Z 序三级方案（本项目最大技术风险）**、构建布局、里程碑 M1–M5、风险与对策、开源项目调研与合规红线、
  **附录 C.2 产品端 C++ 编码红线**。
  **取代 v4（保留可回溯）；本版补「设置面板」缺失的模块条目（§7.11）与验收 A24 —— 原 v4 有 D6 决策、UI 规格与 schema 字段，却无模块条目/无批次/无验收（KI-084）。**
- `MacFolder-UI样式与交互-v8.md` —— **UI 设计规格（当前，已定稿）**（v7 / v6 已于 2026-10-17 按你批准删除，回溯见 docs 索引 §4）：v1→v2 变更对照、
  液态玻璃物理参数表、三条硬规则（禁止玻璃叠玻璃 / 玻璃体必须半透明 / 背景必须有结构）、
  **设置面板三组（外观/行为/数据）+ 定位 clamp + 生效时点**、**条目菜单与状态反馈样式（§11）**、搜索框规格、
  开源依赖与合规、样板复现与 URL 参数表、观感取舍（**已全部闭合**）。
  **v5 补展开形态（D26–D29：居中对称放大 / 默认自己播 / 单一连续容器）；v6 补过渡时长与曲线、**v7 补形变期内容等比 + 单趟 + 逐条目插值（D31）**；其中 v6 补过渡时长与曲线
  （D30：展开 500ms + `cubic-bezier(.4,0,.2,1)`、收起 360ms，用户诉求"缓慢缩放"）。取代 v5（保留可回溯）。**
- [液态玻璃原生落地路径备忘-v1.md](./液态玻璃原生落地路径备忘-v1.md) —— **产品端怎么做出这个效果**：
  SVG/Chromium 效果链 → Direct2D 内建效果的一一映射、DXGI 桌面复制抓帧、三条路线（纯原生 / WebView2 混合 / 不可能路线）
  的代价与风险、对 M4 与 B7 批次的影响。**结论：网页实现无法原样进产品，能落地的是效果链。**
- [MacFolder-工作流程与批次计划-v8.md](./MacFolder-工作流程与批次计划-v8.md) —— **当前施工流程（取代 v7）**：
  门禁 0（夹具必须可被反证）、五条门禁、证据唯一命名与可复现判据、**R0–R6 整改轮** + B0–B8 施工批（**v6 新增 B6b 设置面板**；**v7 新增 B4i 桌面网格吸附**；**v8 新增 B7c 展开动画帧率优化**）、
  **A1–A15 + A18 + A24 + A25 验收矩阵（含作废编号留档）**、5 个参与点、状态词表与缺陷回流；
  **时间盒唯一真源 = R5 1.5–2.5h + B 轮 47–75h = 未完成 48.5–77.5h**（v8 口径；v8 交付时漏算 B7c，已于 2026-10-15 复检轮勘误，见 v8 §B.1）。
- [MacFolder-功能增量建议-v2.md](./MacFolder-功能增量建议-v2.md) —— **功能增量（F1–F20，已定论）**：
  **采纳 7 项**（F1 热键 / F2+F3 条目菜单+失效清理 / F6 撤销 / F15 边缘避让 / F7+F8 状态反馈）；
  **缓议 13 项**（规格已全部写入设计-v6 / UI-v5，采纳时只需改时间盒）。
- [decisions-v3.md](./decisions-v3.md) —— **B0 决策表（D1–D32 + D60/D61，已全部定稿）**：每项含定稿结论、备选代价（留档）与影响批次。**无"待定"项。**
  **v2 更正 D6 的批次指针（→ B6b）；v3 新增 D21（桌面网格吸附，→ B4i）；D22–D32 为 B4i / B7c 各轮的追加决策。**
- [B4i-计划-桌面网格吸附-20261014.md](./B4i-计划-桌面网格吸附-20261014.md) —— **B4i 施工记录（✅ 已完成 2026-10-15）**：S0–S8 全勾、断言数 41/129、门禁 0 两端成立、KI-092/093/094；
- [known-issues.md](./known-issues.md) —— **缺陷登记**：KI-001…**KI-196**，含状态更新规则；
  **§7 为 R5 新增**、**§8 为 R6 新增**、**§15 为设置面板批次审计新增（KI-084）**、
  **§17 为未复检项复检新增（KI-090，文档锚点已修）**、**§18 为复检连带发现（KI-091，已按方案①修复）**、
  **§19 为 B4i 施工新增（KI-092/093/094，均已当场修复）**、**§49–§52 为 D55 复检 / D56 整改 / B5 施工 / KI-186 真实拖放新增**。
- [设计方案审查-R6-v1.md](./设计方案审查-R6-v1.md) —— **R6 只读审查报告**：10 项发现（P1×1 / P2×6 / P3×3）+ 按批落地实施计划 + 实测原始输出。
- [MacFolder-优化清单-v2.md](./MacFolder-优化清单-v2.md) —— **一处看全**：勾选统计与逐条状态见文件（§3 B 批 **9 勾 / 4 未勾**，B6b 于 2026-10-21 收尾；整表 `[x]` **90 / `[ ]` 11**）/
  决策已全部定稿（D1–D32 + D60/D61），外加文件清单（R5 新增 5 升版文档 + 7 处改动）。

## UI 样板（可交互 + 效果图）

**v2 · 液态玻璃（当前）**

- **可交互样板**：[design/MacFolder-UI样板-v2.html](../design/MacFolder-UI样板-v2.html) —— 浏览器打开即可玩（需与 `third_party/` 同目录结构）：
  展开/收起、翻页、右键菜单、拖拽排序、主题与网格切换、设置面板、开源玻璃控件、材质对照、规格标注。
- **效果图**（11 张 1440×900 PNG，位于 `design/`）：收起态、展开态、浅色 4×4、规格标注、空态、窗口覆盖（z 序）、
  目标丢失、向右展开、**设置面板**、**开源玻璃控件**、**材质对照（传统毛玻璃 vs 液态玻璃）**。
- **渲染脚本**：[design/render-v2.ps1](../design/render-v2.ps1)（Edge 无头渲染，可随时重出图）。
- **自检脚本**：[design/selftest-v2.ps1](../design/selftest-v2.ps1)（读回样板自报的运行态，断言主题/玻璃/尺寸/负向参数/滑块读数，
  并跑点击回归用例 —— 曾有一处"点图标展开失效"的缺陷靠它才被钉住；**R5 新增第 4 条用例：收起态图标右键应弹出同源菜单（FD-17）**，
  该用例已用"先跑红、再跑绿"证明它不是永远绿的夹具；过渡动画为观察项，需 `--screenshot` 下人工/截图核验）。
- **第三方库**：[third_party/liquid-glass/](../third_party/liquid-glass/PROVENANCE.md) —— `@avenra/liquid-glass` v1.2.0（MIT），
  出处 / 版本 / tarball 与文件哈希 / 合规判定全部记录在 PROVENANCE.md。**JS 只在样板中使用；产品端按 MIT 数学重写为 C++（无运行时依赖），D61 起不再强制零依赖。**
- **Apple 对齐原型来源**：[third_party/liquid-gl/](../third_party/liquid-gl/PROVENANCE.md) —— `liquid-gl` v3.0.0（MIT，© NaughtyDuk），
  只移植片元着色器的折射数学（宽 bevel + edge^10），**默认不启用**；bundle 哈希与许可证全文见 PROVENANCE。

**v1（已于 2026-10-11 按你的指示删除）**

- 旧的传统毛玻璃样板（`MacFolder-UI样板-v1.html`）与其 8 张 `-v1-0N-*.png`、v1 专用渲染脚本 `design/render.ps1` 已删除。
  其"点图标展开失效"缺陷的修补只改事件处理、视觉与尺寸零改动（分析见 UI 规格 v3 §1.2）。
  如需回溯：`git show v0.1-design-baseline:design/MacFolder-UI样板-v1.html`。

## 环境（本机实测，2026-10-11）

| 组件 | 路径 / 版本 |
|---|---|
| 编译器 | `C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231\bin\Hostx64\x64\cl.exe`（cl 19.51.36257） |
| 环境脚本 | `...\VC\Auxiliary\Build\vcvars64.bat` |
| CMake | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`（4.3.1-msvc1） |
| Ninja | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe` |
| MSBuild | `...\MSBuild\Current\Bin\MSBuild.exe`（18.10.1） |
| Windows SDK | `C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0`（含 `d2d1_3.h` / `dwrite_3.h` / `wincodec.h`） |
| 不存在 | .NET SDK（`dotnet --list-sdks` = 0）、Rust/cargo —— 故不使用相关路线 |

## 目录结构

```
MacFolder/
├─ README.md                 本文件
├─ LICENSE                  MIT 许可证全文
├─ .gitattributes            换行与二进制属性锁定（含 third_party/** eol=lf）
├─ .gitignore
├─ docs/
│  ├─ Windows桌面程序文件夹-设计-v6.md（**当前**）+ `-v5.md` / `-v4.md` / `-v3.md`（保留可回溯；v2/v1 已删）
│  ├─ MacFolder-UI样式与交互-v8.md（**当前**）；v7 / v6 已于 2026-10-17 删除（回溯 `git show ff00b31:docs/<文件名>`）
│  ├─ MacFolder-工作流程与批次计划-v8.md（**当前**）+ `-v6.md` / `-v5.md` / `-v4.md`（保留可回溯）
│  ├─ MacFolder-功能增量建议-v2.md（**当前**，F1–F20 已定论）+ `-v1.md`（保留）
│  ├─ 液态玻璃原生落地路径备忘-v1.md
│  ├─ 设计方案审查-R6-v1.md      R6 只读审查报告（10 项发现 + 落地计划）
│  ├─ decisions-v3.md        B0 决策表（**D1–D32 + D60/D61 已定稿**；v2 更正 D6 批次指针、v3 新增 D21）+ `decisions-v2.md` / `decisions.md`（保留）
│  ├─ known-issues.md        缺陷登记（KI-001…**KI-208**；§7=R5、§8=R6、§15=设置面板审计、§17=未复检项复检、§18=.lnk 夹具、§19=B4i、§49–§53=D55 复检 / D56 整改 / B5 施工 / KI-186 真实拖放 / KI-187 内部外收起、§54=B7c 优化轮 + KI-188…191、§55=B7d 立项诊断 + KI-192、§56–§58=缩放动画三轮 + KI-193…196、§59–§60=B6 持久化 / 多文件夹 + 独立复检 + KI-197…203、§61=B6b 设置面板 + KI-204、§62=B7a-1 抓帧常驻化 + KI-205/206、§63=B7a-2 A 段 + KI-207/208）
│  ├─ MacFolder-优化清单-v2.md  优化清单（勾选 **已勾 91 / 未勾 10**，口径 = 文件内逐条勾选；决策 D1–D32 + D60/D61 已定稿）
│  └─ evidence/              批次证据（探针日志、截图、门禁输出）
├─ design/                   UI 样板 v2（液态玻璃）：HTML + 11 张图 + render-v2 / selftest-v2（v1 已删）
├─ CMakeLists.txt            C++20 / /W4 / /permissive- / utf-8 / UNICODE
├─ src/
│  ├─ main.cpp               入口：命令行分发（--probe-* 走探针，否则托盘常驻）
│  ├─ app/                   SingleInstance（互斥+命名管道）、TrayHost（托盘）
│  ├─ config/                ConfigStore（B1 只做 positions 最小配置；完整 schema 归 B6）
│  ├─ probe/                 ShellDesktopLayer（桌面层发现/挂载）、DxgiCapture（抓帧）、
│  │                          Probe{DesktopLayer,Duplication,DwmBackdrop,GlassChain}
│  ├─ ui/                    FolderWindow（分层窗口 + 钉底 + 位置记录）
│  ├─ shell/                 （B2′ 产出：IconService / ShortcutService / LaunchService）
│  └─ common/                Dpi、Log、CmdLine、Json（自研最小读写器）、Util
├─ build/                    构建产物（.gitignore 已忽略）
├─ tools/                    env-check · regression · prove-gate-can-fail · prove-env-check-can-fail ·
│                            build-b1.cmd（MSVC 构建）· b1-selftest.ps1（B1 自检）；
│                            bench.ps1 由 B4 产出；四支探针以 --probe-* 内置在 exe 内
├─ assets/                   图标、字符串表
└─ third_party/
   └─ liquid-glass/          设计样板用的开源实现（MIT，含 PROVENANCE.md）；产品端不依赖
```

## 构建

**一行（推荐）**：

```bat
tools\build-b1.cmd Release
```

或手动：

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake --preset dev
cmake --build --preset dev
```

产物：`build\bin\MacFolder.exe`

全新 CMake 配置默认关闭探针。在已加载 MSVC 环境的终端里，用同名预设依次执行 `cmake --preset <名称>` 和 `cmake --build --preset <名称>`。

| 预设 | 目录 | 探针 | 用途 |
|---|---|---|---|
| dev | build | 开 | 日常 Release 开发构建 |
| test | build-test | 开 | 独立构建并执行配置、布局检查 |
| experimental | build-experimental | 开 | 独立 Debug 实验构建 |
| release | build-slim | 关 | 发布 |

开发版和发布版都构建后，可执行 `pwsh -NoProfile -File tools/recheck/check-build-modes.ps1` 验证两版的源文件和探针行为。

**发布打包**（走瘦身构建，不含 `--test-*` / `--probe-*`）：

```bat
tools\build-b1.cmd slim                        :: → build-slim\bin\MacFolder.exe（MF_WITH_PROBES=OFF，≈718KB）
powershell -ExecutionPolicy Bypass -File tools\package.ps1
```

`package.ps1` **只打 `build-slim\`**，并在打包前实跑一次 `--test-crashdump`，确认探针确实被拒绝
（`exit=2`）才放行 —— 探针版（≈1627KB，含会杀进程的 `--test-crash` 等全套入口）必须显式加
`-AllowProbes` 才能打包。产物：`dist\MacFolder-<版本>-win64.zip`。

**运行**：

```bat
build\bin\MacFolder.exe                     :: 常驻（托盘 + 桌面挂件）
build\bin\MacFolder.exe --help              :: 查看探针开关
build\bin\MacFolder.exe --probe-desktop-layer
build\bin\MacFolder.exe --probe-duplication
build\bin\MacFolder.exe --probe-dwm-backdrop
build\bin\MacFolder.exe --probe-glass-chain
```

**自检与门禁**：

```powershell
pwsh -NoProfile -File tools\env-check.ps1                  # 环境 11 项
pwsh -NoProfile -File tools\regression.ps1 -Batch B1       # 基线回归
pwsh -NoProfile -File tools\b1-selftest.ps1                # B1 自检（位置/单实例/退出）
pwsh -NoProfile -File tools\prove-gate-can-fail.ps1        # 门禁 0（样板）
pwsh -NoProfile -File tools\prove-env-check-can-fail.ps1   # 门禁 0（env-check）
```

## 里程碑

| # | 内容 | 状态 |
|---|---|---|
| M1 | 四支探针（desktop-layer / duplication / dwm-backdrop / glass-chain）+ 钉底窗口 + 托盘 + 单实例 | **已完成（B1）**：L1 PASS / 复制 PASS / 效果链有余量 / backdrop 未判定 |
| M2 | 图标提取与缓存、快捷方式解析、单击启动 | **已完成（B2′，含 2026-10-13 复检）**：图标/快捷方式/启动三服务 + 三支探针；修 KI-060…KI-074 |
| M3 | 展开/收起、网格布局、拖放、排序、持久化 | **B4 已完成（2026-10-13，含 2026-10-14 独立复检修 KI-076…KI-083）**；**B4i 桌面网格吸附已完成（2026-10-15，A25 实测）**；**B5（拖放与排序）已完成（2026-10-17，含独立复检；2026-10-18 修 KI-186）**；**持久化 = B6（未开始）**；**B6b（设置面板）已补排（v6 新增，2–4h）** |
| M4 | Mac 观感：液态玻璃（折射位移 + 镜面边缘光）、阴影、弹簧动画、分页圆点、深浅色 | 未开始（**需先读[液态玻璃原生落地路径备忘-v1.md](./液态玻璃原生落地路径备忘-v1.md)**：v1 规格里的「产品可选 DWM backdrop」在桌面层挂件上不成立，须走桌面抓帧 + Direct2D 效果链） |
| M5 | 多文件夹管理、自启开关、崩溃恢复、打包与验收 | 未开始 |

> **F 项归位（v4 定稿，v7 沿用）**：[功能增量建议 F1–F20](./MacFolder-功能增量建议-v2.md) 已定论 ——
> **采纳 7 项**折进里程碑：F1 → M5（B6）、F2+F3+F6 → M3（B5）、F15 → M3（B4）、F7+F8 → M4（B7b）；
> **缓议 13 项**不进本版时间盒（F19/F20 → M1 只留共存进程记录，F17 → M3，F10–F13 → M5，F14 → M4，F9/F16/F18 → M4）。
> 验收**生效编号 = A1–A15 + A18 + A24 + A25**（**A24 为 v6 新增**：设置面板三组读写 + 落盘 + 重启保持 + clamp；**A25 为 v7 新增**：拖放落点吸附桌面网格 + 回退一致 + 重启保持）；A16/A17/A19/A20/A21/A22/A23 随缓议作废（原文在批次计划 E 表留档可查）。
> **总量 = R5 1.5–2.5h + B 轮 47–75h = 未完成 48.5–77.5h**（唯一真源：[批次计划-v8 B.1](./MacFolder-工作流程与批次计划-v8.md)；v6 因 **B6b 设置面板 2–4h** 由 40–63h 上调至 42–67h，**v7 因 B4i 桌面网格吸附 2–3h** 再上调至 44–70h，**v8 因 B7c 展开动画帧率优化 3–5h** 上调至 47–75h；**R6 1–1.5h 已执行**，不计入剩余）。

## 硬约束（编码阶段必须遵守）

1. **不注入**真实鼠标/键盘输入到桌面或他人窗口（不用 `SendInput` / `mouse_event` / `SetCursorPos`，不使用全局钩子）；
2. 不 `SetWindowPos` 他人窗口、不 hook 其他进程；
3. 未经用户同意不写自启动项、不改系统设置；
4. 不复制 GPL / 无许可证项目的任何代码（详见设计文档附录 A 与 C）。

## 决策与下一步

**决策已全部定稿**（[decisions-v3.md](./decisions-v3.md)，**D1–D21 无"待定"项**；D1–D20 于 2026-10-11 按推荐默认闭合，**D21 于 2026-10-14 新增**）：

| 组 | 内容 | 状态 |
|---|---|---|
| **D1–D8** | 展开方向 · 网格容量 · 镜像模式 · 开机自启 · 显示名称 · **设置界面复杂度（D6 → B6b）** · 每文件夹独立外观 · 数据目录 | ✅ 已定稿 |
| **D9–D13** | 圆角/时长取代（**已追认**）· B7 拆分与预算 · 三支探针进 B1 · 证据命名 · 材质口径 | ✅ 已定稿 |
| **D14–D19** | 便携模式 · 全局热键键位 · 条目菜单范围 · 撤销作用域 · 搜索过滤 · 运行中指示口径 | ✅ 已定稿 |
| **D20** | 启动后是否收起（**默认不收起**，FD-08 抽出） | ✅ 已定稿 |
| **D21** | **挂件拖动落点 = 桌面网格吸附**（→ B4i；用户 2026-10-14 诉求） | ✅ 已定稿 |

**F 项结论**（[功能增量建议-v2](./MacFolder-功能增量建议-v2.md)）：**采纳 7 项**（F1 / F2+F3 / F6 / F15 / F7+F8）· **缓议 13 项**。

**B1 结论（已完成，证据在 `docs/evidence/B1-*.log`；**下表已按 2026-10-12 复检更正**）**：

| 探针 | 结论 | 关键数据 |
|---|---|---|
| `--probe-desktop-layer` | **L1 PASS**（位置复原亦 PASS） | `SetParent` 成功；挂载后退出 Alt+Tab 顶层枚举、无任务栏按钮；A 组机器判据全过；**新增 A2b：挂载会把窗口搬到 (0,0)，`RelocateAfterMount` 复原并外部复核 = PASS**；B 组（Win+D/全屏/多屏）**未测（需人工）** |
| `--probe-duplication` | **PASS** | 抓帧 10/10；**自反馈 A/B 对照 PASS**（A 组 9216/9216 品红、B 组 0）；分段耗时：仅取帧 ~17.6ms vs 取帧+回读 ~26.4ms → **开销在 GPU→CPU 回读** |
| `--probe-glass-chain` | **有余量** | 三尺寸合计（中位数×5）：96×96 ≈0.2–0.3ms、524×436 ≈2.6–2.8ms、580×492 ≈3.0–3.4ms（均 < 16.67ms 预算）；**位移图 CPU 生成占主导** |
| `--probe-dwm-backdrop` | **⚠ 判定不可复现（原「未判定（熔断）」已作废）** | 同一 exe 连跑 6 次：**4×「未判定（夹具不成立）」+ 2×「两种层级都测到差异（与既有推断不符）」** —— 互斥结论 → 该探针不支撑机器判据（KI-054，未修）。**「backdrop 不生效」及其归因仍是【推断】** |

**B1 期间的关键技术更正（实测，影响设计）**：
1. **Win11 24H2+ 桌面层结构变了** —— `SHELLDLL_DefView` 在 **Progman** 之下，桌面层宿主是 **Progman 名下的 WorkerW 子窗口**（不是旧资料说的"含 DefView 的 WorkerW"）。`--probe-desktop-layer` 已按新结构实现并通过。
2. **桌面复制的帧格式不稳定（复检更正）** —— `ModeDesc` 报 `R16G16B16A16_FLOAT`，但**实际帧在 HDR 与 `B8G8R8A8_UNORM` 之间来回**（12 帧中 4/8）。夹具必须**逐帧按帧格式分支**；B7a-1 的抓帧常驻循环不能假设一次 `GetDesc` 管到底。
3. **`0x052C` 只能发一次** —— 循环发送会累积出 300 个 WorkerW（实测）。
4. **分层窗口的两个陷阱**：`SetLayeredWindowAttributes` 与 `UpdateLayeredWindow` 互斥（err 87）；把 `this` 传 `lpCreateParams` 在本机失败（err 1400），改为创建后手动设 userdata。
5. **`SetParent` 到桌面层会搬走窗口（复检新增）** —— 且 explorer 的异步重定位晚于返回，**函数内部复原是假阳性**；必须在返回后重新定位并外部复核（`RelocateAfterMount`）。
6. **DWM backdrop 的机器判据不成立** —— `DwmSetWindowAttribute(DWMWA_SYSTEMBACKDROP_TYPE)` 返回 OK 且读回一致，但无可见材质；**复检进一步发现该探针判定不可复现**（KI-054），故设计-v4 §4 的归因仍属【推断】，需 B7a-2 用真材质链验证。

**D32 · 面板内部格距 = 桌面网格步长（2026-10-15，用户「按 A 做」）**：展开后 **9 个条目各占一格真实桌面网格**。
面板列/行节距由写死的 `92 DIP + 8 = 100 DIP` 改为**运行时查询到的桌面格步**（`LVM_GETITEMSPACING`，与吸附同一个查询、同一份进程内缓存）；
面板尺寸随之由格步推导 —— **分轴**：`面板 = (2·Mx + 列数·stepX) × (2·My + 行数·stepY)`，`M = max(16 DIP, ⌈(step − 图形)/2⌉)`。
实测（本机 120dpi，步 **95×128**、图形 60px ⇒ Mx=20 / My=34）：面板 `405×420` → **`325×452`**、条目格 `125×125` → **`95×128`**，图标 60px 不变。
**分轴是必须的**：桌面格步本来就不等（纵向那 33px 是**名称行**的空间），取两轴最大值会造出 `(128−95)/2 ≈ 16px` 假边距。
**回退是硬契约**：查询失败/非法 ⇒ 面板**逐值**回到 `324×336 DIP`（既有断言与失败路径一字不变）。
**渲染像素复核**（不只信布局输出）：真帧量得横向 **95.0**／纵向 **128.0 px**，且与旧 pitch 125px 不同 ⇒ 既证明对齐、又证明没走回退；
叠线目视件 [B7c-D32-grid-overlay-20261015.png](./evidence/B7c-D32-grid-overlay-20261015.png)（9 个条目各占一格）。
门禁 `--test-widget` 174→**179** / `--test-layout` 51→**62** / `--test-render` 90 全绿；
**门禁 0 双向证明**（新增 `tools/recheck/prove-d32-grid-step.ps1`，**两类**破坏：公式层 + **接线层** ——
实测接线断掉时 `--test-layout` 仍全绿，正是"两类断言各管一段、缺一不可"的证据）。
决策 [D32](./decisions-v3.md) · 缺陷 **KI-131/132/133** · 契约 UI 升 **v8**（§6 分轴公式与尺寸表 + §7 形变终点）。
**真机口径核对**（读产品运行日志里的真实查询）：日志实测 `px=95x128 baseDpi=120 … fromShell=1` ⇒ 与文档逐值一致；探针注入值 == 真机值 ⇒ 夹具保真（脚本 `tools/recheck/verify-d32-real-machine.ps1`，**性质说明见 KI-134**：这是产品报的数，不是第三方独立量测）。
⚠ **与确认 mock 的一处差异（如实登记）**：mock 的接口只有一个 pitch 参数，只能按**正方形**格步喂（示意 325×424）；
实机两轴 95×128 ⇒ 真面板 **325×452**（高 28px）。轴对齐要求纵向必须用 128，故取 128。
⚠ **旧 UI 规格 v7 与 v6 是否删除，待你一句话**。
⚠ **收起观感仍需你试用回一句**：角落收起是否还"抽一下"（KI-129 的内容错乱已修；角落轨迹诊断见 KI-130 待做）。

**下一步 = B5 · 拖放与排序（M3b）→ B6 · 持久化与多文件夹 → B6b · 设置面板（v6 新增）**：
**B5** = `IDropTarget` · `IDataObject`/`DoDragDrop` 拖出 · 内部排序 ·
落盘顺序 · F2 条目菜单 / F3 失效清理 / F6 撤销（**C.1 开工前先定撤销栈边界语义，设计-v6 §7.9.1**）→ A2、A11、A14、A15。

**B4 已完成并独立复检**（2026-10-13 实现 / 2026-10-14 复检）：LayoutEngine · Renderer · Animator ·
InputRouter · `tools/bench.ps1` · 挂件本体拖动 · 展开方向自动翻转。复检修掉 **5 项缺陷**
（含 **1 项 P0 契约未实现**：设计-v4 §7.6「面板外点击收起」）并补 **2 项门禁盲区**，
断言总数 `--test-layout` 28 / `--test-render` 90 / `--test-widget` **119** / suite **102**（2026-10-14 展开过渡动画优化后实测；
旧记录 86 / 96 已过期）。
详见 [B4-计划 §独立复检轮](./B4-计划-20261013.md) 与 [known-issues §KI-076…KI-089](./known-issues.md)。

**B4i 桌面网格吸附已完成（2026-10-15，D21/A25）**：`DesktopGrid` 只读查询（实测步长 **95×128**，
`LVM_GETITEMSPACING` + 200ms 超时 + DPI 归一 + 回退）· `LayoutEngine::SnapAnchorToGrid` 纯函数 ·
四处接线（初始 / 恢复 / **松手吸附** / DPI 变更）· **拖动中自由跟手、松手吸附到格点（误差 0px）且仍完整可见** ·
吸附幂等（重启后逐像素保持，见 KI-093 的两层判据）。断言 `--test-layout` 28→**41**、`--test-widget` 119→**129**
（含 7 条**接线层**断言）；门禁 0 双向证明两端成立（数学层 + 接线层）。施工中修 **KI-092 / KI-093 / KI-094**
（均当场修复），并闭环 **KI-091**（探针夹具出 evidence）。详见 [B4i-计划](./B4i-计划-桌面网格吸附-20261014.md) 与 [known-issues §19](./known-issues.md)。
⚠ **A25 多屏吸附未测**（本机单屏，如实登记）。

> ⚠ **B4 + B4i 仍待你试用拍板（参与点 3）**：单击展开/收起 · **拖动挂件（松手吸附手感）** · 翻页 · **点到别处是否收起**。
> A6 真机缩放目视 · A12 多屏回收 · A18 任务栏矩阵三项**仍未测**（见 B4 计划末节）。

**展开动画已按用户口径重做（2026-10-15，D26/D27/D28）**：先修 **P0（KI-106）**——点击展开后约 0.6 秒
面板自行收起（根因：「失去激活」被误当作「用户点了窗外」，实为系统回滚前台变更）；
再按用户三轮口径定稿动画形态：
**① 窗口逐帧真实长大**（每帧 `SetWindowPos`，中心铺开：尺寸与中心同时插值 ⇒ 四条边都在动）
**② 内容随窗口缩放**（块与面板两趟**共用同一足迹**的 fill 变换 ⇒ 整体放大、无重影）
**③ 与 Windows 设置解耦**（本动画完全自研，不再拿 `SPI_GETCLIENTAREAANIMATION` 当硬闸门；
默认自己播，`--no-anim` 显式关闭）
**④ 展开形态改为「以图标中心对称放大」**（用户：「像手机打开软件那样自然的放大过渡，
而不是像某一侧展开」⇒ 落位不再分下/右，`ExpandDir`/翻转/避让**整体删除**；见 **D29**）。
⚠ 挂件贴屏幕角落时居中会被 clamp 推开，退化为"从角落向外长大"（需移到离边较远处才是完整效果）。
实测：真机裸启动窗口 `120×85 → … → 405×420`（对称放大，11 个尺寸、9 个中间尺寸，终值=面板尺寸）；
两端帧与收起态/展开态基线 **sha256 逐字节相同**；断言 `--test-widget` **165** / `--test-render` **90** /
`--test-layout` **51** 全绿；**双向证明** 2 组（窗口生长、动画默认口径）均两端成立。
决策见 [decisions-v3 D26/D27/D28/D29](./decisions-v3.md)，缺陷与教训见 [known-issues §25–§31](./known-issues.md)。
定序序列图：[ANIM-scale-strip-20261015.png](./evidence/ANIM-scale-strip-20261015.png) ·
[ANIM-right-strip-20261015.png](./evidence/ANIM-right-strip-20261015.png)。
⚠ 本主题经 **4 次口径修正**（各自缩放→取景框揭示→共用足迹缩放→方向改右），每次机器断言都全绿、
靠**定序帧目视 + 用户试用**才发现 ⇒ 已把"先出 mock 图确认形态、再改产品代码"固化为惯例；
并新增两条"夹具必须对齐产品默认值"的教训（KI-113 / KI-115，同族第十四、十五次）。
