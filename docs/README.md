# docs/ 索引 —— 哪份是现行、哪份是历史

常用入口 · [项目说明](../README.md) · [批次计划](MacFolder-工作流程与批次计划-v8.md) · [决策记录](decisions-v4.md) · [已知问题](known-issues.md) · [发布验收](B8-验收清单-20261130.md)

[当前审查报告与状态](current-status.md) · [历史 README 快照](README-history-20261223.md)

> **维护规则**：**每次升版/新增文档时同步本文件**（与 [批次计划-v8 §F.1](MacFolder-工作流程与批次计划-v8.md) 的"改版新建文件"规则配套）。

文档沿用同级路径，方便从历史报告和设计方案互相跳转。按用途查阅下方分类，旧版本见第 4 节。

<details>
<summary>展开历次索引更新记录</summary>

> **此前同步**：2026-12-20（**排查报告 P1 收口**）：[known-issues §106](known-issues.md) 新增 **KI-302~KI-307** —— P1-5（`--config`/配置损坏不再改写 HKCU Run，否则会删掉用户真实自启项）· P1-6（落盘失败如实反馈并跳过注册表/热键副作用）· P1-4（首启默认空文件夹，演示项收进 `--demo`）· P1-7（门禁计数漂移实为**三处**：`run-gate.ps1` 的 `settings Expect 77→81`，README 956 → **964**）· KI-306（VS 升到 MSVC 14.52 后 `FolderWindow.cpp` 取 private `WndProc` 地址报 C2248、工程编不过）· KI-307（`test-crash` 的 A5「真的写过」连跑负载下抖动，**待拍板**）。门禁 **964 项 ALL GREEN**（`app 69 / settings 81`）；产品路径已实机验证（伪造已启用自启项跑 `--config` 夹具 ⇒ 值未被删）。**未新增 .md**；证据顶层文件 600 → **602**（两次全量门禁日志）。
> **上一处同步**：2026-12-20（**排查与清理轮**）：新增 [MacFolder-排查与清理报告-20261220.md](MacFolder-排查与清理报告-20261220.md)（30 条问题 + 清理记录 + 一致性核对）与 [MacFolder-文件状态记录-20261220.md](MacFolder-文件状态记录-20261220.md)（已清理/已修改/保留/待确认四态登记，含 C/M/K/U 编号）；仅删除 `.gitignore` 覆盖的 4 项未跟踪垃圾（`_trash-20261027/`、`_trash-20261103/`、`build-verify/`、过期日志 1 条，共 4,263 文件 / 378.19 MiB），未改既有源码与契约正文。计数更新为 **29 份 md / 25 个证据目录 / 顶层 600 个文件**。
> **上一处同步**：2026-11-30（**UI/动画专项审查**）：[known-issues §104](known-issues.md) 新增 **KI-295/296/297/298** —— 形变期误画空态占位（空文件夹展开时虚线框+文案浮在桌面上，根因是形变单趟把 `expandProgress` 硬写成 1.0 ⇒ 空态闸门恒真）· 设置面板拖动滑块**逐帧落盘**（KI-284 只修了首末两端，`WM_MOUSEMOVE` 走默认 `commit=true`；门禁此前用 `commit=false` 自证）· D72 重组缓存位图**跨 RT 复用**（尺寸/DPI 变化后整段动画画不出玻璃）· KI-290 固定画布「透明区吃点击」（仅登记）。破坏验证：去掉 `!morphHere` ⇒ 差异 1576px 报红；`if (false && draggingRow_>=0)` ⇒ `move=1` 报红。门禁 **954 → 956 全绿**。
> **上一处同步**：2026-11-30（**按模块审查的三条 P2**）：[known-issues §103](known-issues.md) 新增 **KI-292/293/294** —— 设置面板 `EndDraw` 失败**丢弃重建** RT（原先永久冻结且点击仍生效）· DPI 变化后**重设"…"截断**（判据改为"当前格式指针是否已设 trimming"）· 撤销「移除引用」时备份恢复失败**降级为 NeedFile**（条目照常回来、提示如实）；三条都补了断言（`settings 75→77` / `undo 23→29`）并做过"退回旧写法 ⇒ 必须报红"的破坏验证，门禁 **946 → 954 全绿**。
> **上一处同步**：2026-10-28（**外部审查修复轮**）：从零读代码审查（`src/` 全量 19.5k 行）的结论落地，known-issues 追加 **§85 / KI-236…246**（P0×3：撤销后条目状态陈旧 · 图标失败逐帧重解码+逐帧刷盘 · 宿主快照服务持锁做裁剪模糊；P1×6：`.lnk` 重复解析 · `Undo` 默认分支可清空面板 · 抓帧回调生命周期 · `BlurBox3` 冗余分配 等）；玻璃合成去掉逐像素三角函数重算，**出图逐字节不变**（21 张 PNG 聚合 md5 一致）；另修 **KI-231①**（生长动画期点条目无反应 ⇒ 排队到落定，新增 `LayoutEngine::CellIndexAtPoint` + 17 条断言，见 §86）；计数 **25 份 md / 583 文件**，门禁 **879 项全绿**。
> **上一处同步**：2026-10-25（**D76 维持 Win32**）：用户决定「**不换了，就用win32**」——**D75 撤回**；WinUI 3 探针/预览仅作历史，产品继续 Win32 + D2D + ULW（D74 不变）。计数 **25 份 md / 583 文件**。
> **上一处同步**：2026-10-25（**WinUI 3 UI 草稿**）：新增 [WinUI 3 UI 规格 v1（草稿）](MacFolder-WinUI3-UI规格-v1.md) 与 `design/winui3-preview-v1` 静态预览；**用户随后决定暂停**（「算了不改了先这样」），草稿保留、未定稿；产品仍是 Win32/D74。计数 **25 份 md / 583 文件**。
> **上一处同步**：2026-10-25（**WinUI 3 方向同步**）：新增 [项目同步-20261025-WinUI3](项目同步-20261025-WinUI3.md) —— 记录 C1 桌面宿主快照探针（通过但被否决：静态帧不是实时）、WinUI 3 + `DesktopAcrylicBackdrop` 探针（实时/截图可见，完全无边框失效、近无边框可用、系统磨砂非 v5 折射）、**D75 方向**（WinUI 3 + 系统 Acrylic；D74 保留；旧设计/UI 契约只描述 Win32，WinUI UI 需另立版本）。**产品代码未改**；计数 **24 份 md / 583 文件**。
> **上一处同步**：2026-10-25（**液态玻璃开源对标 v1**）：新增 [液态玻璃开源对标-差距与改动-v1](液态玻璃开源对标-差距与改动-v1.md) —— 开源地图（Web/SVG · Shader · 平台封装 · 原生 Windows 四族）· 对比矩阵 · **G1–G9 差距** · **I1–I10 改动问题** · A–E 路线 · 可反证探针顺序；**不改产品代码、不含施工结论**。计数 **23 份 md**。
> **上一处同步**：2026-10-25（**代码审查修复轮 / D74**）：逐条修复审查发现的 **P1 拖入串窗 / 占位漂移 / 线程生命周期**、**多文件夹桥**、**配置/JSON/路径安全**、**OleDrop 边界**、**GDI/句柄/图标/撤销备份泄漏**、**Capture 忙等 / 单实例管道 / DComp / Glass / Renderer**；新增 **D74**（任何截图/录屏必须可见：移除全部 WDA，产品停止读屏背板，玻璃退回 `hasBg=false`）；known-issues 追加 **§81 / KI-217…224**；门禁 **68/149/288/71/34/39/68/57/19/38/23 全绿**（widget/settings 新增 `WDA_NONE`；drop 新增多窗口隔离/路径安全；config 新增极端 number/既有备份）。
> **上一处同步**：2026-10-25（**项目文件整理轮**）：只做索引纠偏 + 代码去重，**不改任何契约** —— 计数改正为 **22 份 md / 21 个证据目录 / 顶层 581 文件**；补登 **8 个未入索引的证据目录**（`AUDIT-ui-20261022`、`B4k-align`、`B7c-morph-*`、`ios26-glass-20261022`、`dump-check`、`B7a2C-parity-gates-20261022`），并**删除**被 `-final` 取代的 `B7a2C-gates-20261022-1319`（154 文件，用户批准；git 历史可回溯）；known-issues 上界 **208→216**、decisions 补到 **D73**、勾选统计 **91/10→93/8**。代码侧：probe 判定表装置收进 `src/probe/ProbeGate.h`（8 支探针）、删 `Log::Hr` 死代码、`BackdropView`/`BackdropInput` 合并为 `ui/Backdrop.h`、`Material.cpp` 两段折射场循环去重、`Renderer.cpp` 背板贴图块提取；门禁 **11 支计数不变**（68/149/287/70/34/39/59/57/19/32/23，fail=0）。
> **上一处同步**：2026-10-22（**iOS 文件夹玻璃启用 · D62**）：`liquid-gl` 宽折射带 + squircle + 方向性边光 + 内阴影；**只改面板，不压暗/不模糊背景**；新增 **UI v9 增量**、**D62**、KI-211 结案；**KI-212/213 修复**（首开预热、收起/展开同材质）；material **39/0**、render **122/0**、widget **260/0**，十一支全绿；证据 `B7a2C-*`。勾选 **91/10**。
> 上一处同步 = 2026-10-21（**B7a-1 抓帧常驻化轮**）：known-issues 追加 **§62** —— 新增 `src/capture/CaptureService.{h,cpp}`（每 output 一个 duplication / 专用线程 / 脏区过滤 / `Suspend` / `ACCESS_LOST` 重建 / HDR 分支 / 跨屏纯函数），**KI-041 闭合**，新增 **KI-205**（设计 §7 缺模块条目）/ **KI-206**（动态壁纸使"静止零帧"不可判定）；**S1 裁定 CPU 回读路线**（580×492 `map` p95 0.16–0.22ms；B1 的 17.1ms 是等待）；门禁 `--test-capture` **27/0**、`--test-capture-break` exit=2，既有九支 + 新支 = **260/94/68/47/57/19/57/32/23/27** 全绿；长时 CPU 3.27%（活跃）/ **0.00%**（空闲）。**尾巴**：未接 App 生命周期（B7a-2）、真实多屏/真实 `ACCESS_LOST` 未制造。证据 `B7a1-capture-*` / `B7a1-regression-*`。勾选 **91/10**。
> 上一处同步 = 2026-10-21（**B6b 施工 + 收尾轮**）：known-issues 追加 **§61 / KI-204** —— `SettingsWindow`（三组九行 / 自绘控件 / 三入口同一窗口 / 改即落盘 / 396 DIP + DPI 等比 + 四边 clamp）；**KI-084 / KI-200 闭合**，热键冲突气泡的"随 B6b 交付"错话已改；门禁 `--test-settings` **57/0**、`--test-settings-break` exit=2，既有 **260/94/68/47/57/19/32/23** 全绿；**门禁 #1 全清重建 0 warning / 0 error（46 步）**；**新增 2 条接线层断言**（面板菜单 id 真的派发到钩子）+ 破坏验证（删 `case kPanelMenuSettings` ⇒ 报红 → 还原重编 ⇒ 回绿）；A4 复测 CPU 0.00% / 工作集 33.62（收起）·43.39MB（展开）⇒ KI-198 继续挂。**尾巴 = KI-204**（托盘项→开窗那一跳无运行时断言；A18 浅/深截图转 B7b）。证据 `B6b-gates-*` / `B6b-test-settings-*` / `B6b-gate0-dispatch-*` / `B6b-bench-*`。勾选 **90/11**。
> 上一处同步 = 2026-10-21（**B6 施工轮 + 同日独立复检**）：known-issues 追加 **§59 / KI-197…200** 与 **§60 / KI-201…203**（复检：六处定向破坏、A5 敏感度与接线层两处缺口已修）；**同日按用户裁定落 D60**（删除从未生效的 `expand` 字段，KI-197 闭合；settings 10 → 9 字段，读侧容忍旧键并记日志）；`settings` 全字段 + `folders[]` + **`schema 1→2` 迁移**落地（KI-032/038/039 闭合），托盘 6 项 / 面板 7 项 / 管道指令 / 全局热键 / 自启（默认关）全部接上；门禁 `--test-config` **47/0** · `--test-app` **57/0** · `--test-crash` **19/0** + 既有 **260/94/68/32/23** 全绿，三支门禁 0 均 exit=2；**A4 初测：CPU 0.00% 通过、工作集 42.36/45.09MB 超 40MB（KI-198）**。证据 `B6-gates-*` / `B6-gate0-*` / `B6-bench-*`。勾选 **89/12**。
> 上一处同步 = 2026-10-21（**D59 · 亚像素内容几何轮**）：known-issues 追加 **§58 / KI-196** —— 窗口仍整数（向外取整）、**内容按精确小数缩放/平移**（`RenderInput::viewportF`），消掉末段"隔 1~3 帧跳 1px"的整数台阶；证据 `D59-gate-proof-*`（控制组 / 三处破坏 / 还原三段）。门禁 **260 / 94 / 68**。仍未闭合：**§56.1** 三条（翻页首帧 `alpha=0` / 非方形端点首帧跳 / 逐帧重建呈现链）；勾选 **88/13**（2026-10-21 同日闭合 **KI-089③**「改契约：维持淡出」与 **B7c 收尾**，见 known-issues §54.4）。
> 上一处同步 = 2026-10-21（**D57 + D58 · 缩放动画丝滑化轮**）：known-issues 追加 **§56 / KI-193…195**（反向接续·动画期命中守卫·弹簧口径对齐）与 **§57 / D57+D58**（点火改自投消息 `WM_APP+11` + `AnchorClockToNow`；视觉位移判停：每帧 ≤0.12px 且剩余 ≤1px，`dur` 降为上限）；实测展开 500→**421~437ms**、收起 360→**328ms**，门禁 **252/90/68** 全绿。仍未闭合：**§56.1** 三条（翻页首帧 `alpha=0` / 非方形端点首帧跳 / 逐帧重建呈现链）+ **§57.3 末段整数台阶**（下一步 = 亚像素内容绘制），勾选 86/11。
> 上一处同步 = 2026-10-20（**B7d 立项诊断轮 · 用户终止转交接**）：known-issues 追加 **§55 / KI-192**（D54 抖动率的间歇性红**已定性为环境干扰**：同一 exe 20 分钟内 24.6%↔0.0%，且 HEAD 原始代码同样报红）；结论 = **「工作与 vsync 重叠」方案不成立**（反证实验：帧耗时严格 = 工作 + flush）、**ζ 保持 0.80**（A/B 实测抖动非 ζ 所致）；证据 `B7d-arch-diagnosis-*`，工具 `b7d-*.ps1` 六支。同日上一轮为 **B7c 每帧分配优化轮**（§54 / KI-188…191，勾选 86/11）。
> 上一处同步 = 2026-10-17（**B5 拖放与排序施工轮**）：known-issues 范围更新到 **KI-185**（新增 §51）；§5 补 **`B5-*`** 证据行；[tools/recheck/README.md](../tools/recheck/README.md) 补 **D 轮夹具节**。
> 上一处同步 = 2026-10-16（**D55 完整独立复检** + **D24–D55 索引同步轮**）：新增证据目录行 `D55-*`；known-issues 范围更新到 **KI-180**。
> ✅ 上一处滞后的 **D33–D54 各轮索引同步已在本轮补齐** —— [优化清单](MacFolder-优化清单-v2.md) 新增 **§2.7「D24–D55 各轮入账」**与 **B7c** 行、[README](../README.md) 状态行正文重写到 D55（改前停在 2026-10-15 的 D32 前后）。

</details>

---

## 1. 现行契约（**改代码前只认这几份**）

| 文档 | 管什么 | 版本 |
|---|---|---|
| [Windows桌面程序文件夹-设计-v6.md](Windows桌面程序文件夹-设计-v6.md) | **技术设计唯一真源**：目标/非目标、验收 **A1–A15 + A18 + A24 + A25**、交互与视觉规格、架构与模块、ConfigStore schema 2、桌面层 Z 序三级方案、编码红线附录 C.2 | **v6（现行）** |
| [MacFolder-UI样式与交互-v8.md](MacFolder-UI样式与交互-v8.md) | **UI 规格唯一真源**：液态玻璃物理参数、三条硬规则、设置面板三组、条目菜单与状态反馈、展开形态（D26–D29）、**过渡时长与曲线（D30）**、**形变期内容模型（D31）**、**面板尺寸/格距 = 桌面网格步长（D32：§6 分轴公式与尺寸表、§7 形变终点 = 真实桌面格位）** | **v8（现行；§2 面板材质由 v9 增量取代）** |
| [MacFolder-UI样式与交互-v9-苹果文件夹玻璃.md](MacFolder-UI样式与交互-v9-苹果文件夹玻璃.md) | **v9 增量（D62）**：iOS 文件夹玻璃对齐 —— `liquid-gl` 宽折射带、squircle、方向性边光、内阴影/轻外投影；**只改面板，不压暗/不模糊背景** | **v9（增量，现行）** |
| [MacFolder-工作流程与批次计划-v8.md](MacFolder-工作流程与批次计划-v8.md) | **施工流程 + 时间盒唯一真源**：门禁 0 / 五条门禁、证据规范、R0–R6 整改轮、B0–B8 施工批（含 **B4i / B6b / B7c**）、验收矩阵、参与点、**时间盒算法** | **v8（现行）** |
| [decisions-v4.md](decisions-v4.md) | **D78–D80** 私有工作集、单页收行和便携发布 | **v4（现行增补）** |
| [decisions-v3.md](decisions-v3.md) | 原决策表，未变更的条目继续生效 | v3 |
| [known-issues.md](known-issues.md) | **缺陷登记 KI-001…KI-314** + 状态更新规则 | 逐条维护 |

> **一句话优先级**：**设计 + UI 定"做成什么样"，批次计划定"怎么做、多少工时"，decisions 定"当初为什么这么定"。**
> **⚠ 2026-10-25 方向同步**：**D76 维持 Win32**（D75 的 WinUI 3 方向已撤回）；设计 v6 / UI v8+v9 仍是 **Win32** 契约。WinUI 3 探针/预览仅历史。[项目同步](项目同步-20261025-WinUI3.md)。
> 数字冲突时：**时间盒一律以批次计划 v8 §B.1 为准**（FD-23 教训）。

## 2. 现行辅助文档

| 文档 | 管什么 |
|---|---|
| [当前审查报告与状态](current-status.md) | **唯一现行问题清单与待验收总表**（截至 2026-12-28 Batch 4–11 基线，已解决 28/34 项 REV，当前仅剩 6 项，P1=0）；带日期历史报告仅保留当时快照 |
| [补充审计](MacFolder-补充审计-20261220.md) | 拖动、DPI、鼠标捕获、撤销、设置与文件保存，含 X-01 至 X-07 的复现和修复记录 |
| [排查与清理报告](MacFolder-排查与清理报告-20261220.md) · [文件状态记录](MacFolder-文件状态记录-20261220.md) | 2026-12-20 的审查发现、清理范围和当时保留各目录的原因 |
| [UI 观感审计](MacFolder-UI观感审计-20261207.md) | 空态裁切、文字对比度、角标与设置面板的实测结果 |
| [MacFolder-优化清单-v2.md](MacFolder-优化清单-v2.md) | **历史进度快照（2026-10-22/10-25）**：记录 R0–R6 与 D24–D55 早期入账；**现行未决项与待验收状态请以 [current-status.md](current-status.md) 为准** |
| [MacFolder-功能增量建议-v2.md](MacFolder-功能增量建议-v2.md) | **F1–F20 逐条结论**（采纳 7 / 缓议 13） |
| [液态玻璃原生落地路径备忘-v1.md](液态玻璃原生落地路径备忘-v1.md) | **产品端怎么做出液态玻璃**：SVG/Chromium 效果链 → Direct2D 的映射；结论=网页实现无法原样进产品 |
| [液态玻璃开源实现调研-v1.md](液态玻璃开源实现调研-v1.md) | **C 段算法来源**：Avenra / liquid-glass-js / nkzw / rdev / mizuui（全 MIT）对照 · 采纳口径 · 0.5× 标定 · 已知边界 |
| [液态玻璃开源对标-差距与改动-v1.md](液态玻璃开源对标-差距与改动-v1.md) | **2026-10-25 对标评估**：开源四族地图（含同架构 `electron-liquid-glass`）· 当前上屏基线 · 对比矩阵 · **G1–G9** 差距 · **I1–I10** 改动问题（D74/零拷贝/帧预算/门禁/许可）· **A–E** 路线与探针顺序 |
| [项目同步-20261025-WinUI3.md](项目同步-20261025-WinUI3.md) | **2026-10-25 方向同步**：C1 快照探针（通过但被否决）· WinUI 3 + Acrylic 探针（实时/截图可见；无边框失效、近无边框可用）· **D75** · 旧契约只描述 Win32、WinUI UI 待立项 |
| [MacFolder-WinUI3-UI规格-v1.md](MacFolder-WinUI3-UI规格-v1.md) | **WinUI 3 UI 草稿（已暂停）**：Acrylic + v5 软边/面光，无折射；324×440 参考；动效 500/360ms；待定 U1–U4 |
| [Apple液态玻璃对齐-实验-v1.md](Apple液态玻璃对齐-实验-v1.md) | **Apple 对齐实验**：官方参照拆解 · 控制中心风格原型（squircle/方向性边光/内阴影/外投影）· 受控 A/B · **为何还不能叫「一模一样」** · 三条下一步 |
| [MacFolder-UI与动画审计-20261022-v1.md](MacFolder-UI与动画审计-20261022-v1.md) | **UI/动画实机审计（2026-10-22）**：不采信历史"已修"结论，逐项重测 P1/P2 现象 + 证据路径 + 复现命令（B7b 排期依据） |
| [设计方案审查-R6-v1.md](设计方案审查-R6-v1.md) | R6 只读审查报告（10 项发现 + 落地计划） |
| [代码审查-性能与安全-v1.md](代码审查-性能与安全-v1.md) | PF/SEC 十项（已登记为 KI-034…043）；其 §4 的 8 条并入设计附录 C.2 |

## 3. 批次计划文本（施工记录，非契约）

| 文档 | 批次 |
|---|---|
| [B1-计划-20261012.md](B1-计划-20261012.md) | B1 骨架 + 四支探针 |
| [B2-计划-20261012.md](B2-计划-20261012.md) | B2′ 外壳服务 |
| [B4-计划-20261013.md](B4-计划-20261013.md) | B4 窗口/网格/展开收起（含独立复检轮） |
| [B4i-计划-桌面网格吸附-20261014.md](B4i-计划-桌面网格吸附-20261014.md) | **B4i 桌面网格吸附（✅ 已完成 2026-10-15）** |
| [B7a2-计划-材质链-20261021.md](B7a2-计划-材质链-20261021.md) | **B7a-2 材质链（A/B/C 段均已完成）**：A/B/C 分段 · 接线与保底材质 · 范围边界 · KI-207 口径变更 · C 段折射标定与边界 |
| [B7a1-计划-抓帧常驻化-20261021.md](B7a1-计划-抓帧常驻化-20261021.md) | **B7a-1 抓帧常驻化（✅ 已交付 2026-10-21）**：S1 成本闸门与路线裁定 · 服务/线程模型 · 五条验收映射 · 范围边界与遗留 |
| [B7b-计划-细节与主题-20261024.md](B7b-计划-细节与主题-20261024.md) | **B7b 细节与主题（历史施工计划）**：记录主题（D73）、分页圆点、F7 运行中指示点与 4a/4b 外投影矩阵规划；现行状态见 [current-status.md](current-status.md) |
| [B8 验收清单](B8-验收清单-20261130.md) | 发布包、安装与卸载验收记录（已同步 D78/D80 裁定；剩余实机验收见 [current-status.md](current-status.md) §1 REV-09） |

> 这些是**执行记录与计划**，契约以 §1 为准。**新增批次时在同一命名规则下补一份。**

## 4. 历史版本（保留可回溯，**不要照它施工**）

| 现行 | 被取代并**已删除**的旧版（2026-10-15 用户批准） |
|---|---|
| 设计 **v6** | 设计 v5 / v4 / v3（另 v2/v1 早已于 R0/R5 删除） |
| UI **v8** | **v7**（v7 = v6 + 形变期内容等比/单趟 D31；v8 = v7 + 面板格距 = 桌面网格步长 D32）—— **v7 与 v6 已于 2026-10-17 按用户批准删除**；v5/v4/v3 已于 2026-10-15 删除 |
| 批次计划 **v8** | 批次计划 v7 / v6 / v5 / v4（另 v3/v2/v1 早已删除） |
| decisions **v4（增补 v3）** | decisions-v2 / decisions.md（v1） |

**回溯命令**（删除后仍可取回；`ff00b31` = **删除前最后一个包含它们的提交**）：

```powershell
git show ff00b31:docs/MacFolder-UI样式与交互-v5.md    # 本次删除的 12 份：换目标文件名即可
git show ff00b31:docs/Windows桌面程序文件夹-设计-v5.md
git show ff00b31:docs/MacFolder-工作流程与批次计划-v7.md
git show ff00b31:docs/decisions-v2.md
git show v0.3-design-fixed:docs/<文件名>              # R5 删除的更早那批
git show v0.1-design-baseline:design/MacFolder-UI样板-v1.html   # 样板 v1
```

> **UI v7 / v6 的现行状态**：**两者均已于 2026-10-17 按用户批准删除**，当前唯一现行版 = **v8**。
> 回溯基线取**删除前最后一个包含它们的提交**（`git show ff00b31:docs/<文件名>`）。

> ⚠ **正文里的链接已按规则处理**：指向这 12 份的 **389 处 markdown 链接已转为纯文本**
> （保留标签、去掉目标，避免断链；工具 `tools/recheck/unlink-removed-docs.ps1` 可复核）。
> 故文中仍会看到 `设计-v4 §3`、`UI-v4 §7` 这类写法 —— 它们是**历史引用**，取原文用上面的命令。
> ⚠ **产品/工具代码注释里仍有 57 处提到旧版名**：那是**历史依据**的记述（改写需逐条核对章节号
> 在当前版是否仍存在），本轮**未做批量改写**，如实登记为待办。

**可用的回溯 tag**：`v0.1-design-baseline` · `v0.1.1-r0-plan-v2` · `v0.2-design-baseline` · `v0.3-design-fixed` · `v0.4-design-reviewed` · `v0.5-b1-probes`

## 5. `evidence/` 证据目录

2026 年 10 月的部分历史运行日志和 10 月 22 日的动画序列已[归档](evidence/archive/index.csv)。索引按原路径记录 ZIP 条目和 SHA-256，相同内容共用一个条目。汇总报告、负向证明和文档直接引用的文件留在原处。

在仓库根目录用 PowerShell 7 查询或还原。路径相对于 `docs/evidence/`，还原命令返回新建的临时目录，并逐个校验文件，不覆盖工作区。

```powershell
./tools/agent/read-evidence.ps1 -List -Filter 'ENV-check-*' | Select-Object -Last 5
$copy = ./tools/agent/read-evidence.ps1 -Filter 'AUDIT-ui-20261022/widget/*'
```

**命名规范**（D.1）：`<BATCH>-<slug>-<yyyyMMdd-HHmm>.<ext>`；证据必须**可复现**（命令 + 环境 + 允许差异区域）。

| 子目录 | 内容 |
|---|---|
| [AUDIT-ui-20261207](evidence/AUDIT-ui-20261207/) · [UI-fix-20261210](evidence/UI-fix-20261210/) | UI 审计原图与修复后的对照结果 |
| [B7b4-matrix-20261130](evidence/B7b4-matrix-20261130/) | 深浅主题在不同网格下的对照截图 |
| [B8-packaging-20261130](evidence/B8-packaging-20261130/README.md) | 发布包与安装验收记录 |
| `B2-icons-out` / `B2-selftest-out` | 图标导出 PNG + 快捷方式解析表 + B2′ 自检原始输出 |
| `B4-layout-out` / `B4-layout-break-out` | 几何判定表（含**破坏模式**输出，门禁 0 证据） |
| `B4-render-out` / `B4-render-break-out` | 渲染判定表 + 6 状态 PNG（含破坏模式） |
| `B4-widget-out` | 真窗口集成报告 + 展开定序截图 |
| `B4-selftest-out` | B4 自检套件的原始输出（含门禁 0 双向证明） |
| `B4-bench-out` | 帧时/CPU/工作集采样 |
| `ANIM-*` | **展开动画轮（2026-10-15）**：`ANIM-grow-real-*`（真机窗口生长）· `ANIM-scale-gate-*`（三支门禁逐轮）· `ANIM-recheck-gate-proof-*` / `ANIM-recheck-report-*`（**独立复检双向证明与报告**）· `ANIM-zoom-models-compare-*.png`（改码前的形态确认图）· **D32 三件**：`B7c-desktop-grid-align-mock-*.png`（改码前对照件，用户据此回"按 A 做"）· `B7c-D32-grid-overlay-*.png`（真渲染帧叠桌面格线）· `ANIM-d32-grid-step-proof-*.log`（**门禁 0：公式层/接线层两类破坏双向证明**）· `B7c-D32-real-machine-*.log`（真机口径核对：读产品日志里的真实 Shell 查询） |
| `D36-*` … `D54-*` | **D36–D54 各轮证据（2026-10-16 · 逐轮结论见 [优化清单 §2.7.1](MacFolder-优化清单-v2.md)）**：每轮必带 `<Dnn>-gate-proof-*`（**门禁 0 双向证明**）+ 该轮的量测/对照件 —— `D36-inset-models` · `D38-collapse-tail-models` · `D41-timing-curves` · `D42-spring-zeta` · `D43-endpoint-{gap,fixed}` · `D53-{shape-compare,neg-proof,build-deps-proof}` · `D53b-collapse-{before,after}-p010` · `D54F-composition-counter` 与 `D54F-trace-*`（**已弃用判据的留痕**：`cRefresh` 差值不是 vblank 计数）。各轮门禁逐轮日志沿用 `ANIM-scale-gate-dnn*` 前缀 |
| `D55-*` | **D55 完整独立复检（2026-10-16 · 覆盖 `dd109df` 之后全部 39 个产品提交）**：`D55-recheck-*`（主复检：控制组 + 7 个破坏点 + 逐字节还原核对）· `D55-repeatability-*`（**夹具可重复性对照** —— 同二进制两遍即有 17 张帧不同）· `D55-supplement-b4h-*`（D48 水平收敛的忠实复现）· `D55-recheck-report-*.md`（**报告**）· 三支门禁逐轮 `ANIM-scale-gate-d55{ctl,B1..B7,restore,final}-*` |
| `D56-*` | **D56 · D55 复检整改轮（2026-10-16）**：`D56-build-warnings-*`（**门禁 #1 的 warning 计数**：全清重建 `0 warning / 0 error`，工具 `tools/recheck/verify-build-warnings.ps1`）· `D56-gate-proof-*`（**验收 + 门禁 0 双向证明**：控制组 236/90/68 → KI-179 破坏报红 → KI-177 破坏报红 5 条 → 收尾回绿；含"删除前后画面逐字节不变 11/11"对照） |
| `KI186-*` | **KI-186 · 真实拖放修复（2026-10-18）**：`KI186-gate-proof-*`（**门禁 0 双向证明**：基线绿 → 退回 `CoInitializeEx` 后 OLE 前置断言报红 → 还原重建回绿；含 1621 失败首跑留痕 —— "还原用 Copy-Item 保留旧 mtime ⇒ 根本没重编译"，与 KI-170/171 同族）· `KI186-real-launch-*`（**真机启动**：`RegisterDragDrop 成功` + 修复前 3 次失败的对照）· 门禁逐轮 `ANIM-scale-gate-ki186{b,c,d}-*` |
| `D59-*` | **D59 · 亚像素内容几何（2026-10-21）**：`D59-gate-proof-*`（**门禁 0 双向证明**：控制组 260/94/68 全绿 → 三处同时打断（断接线 / 几何取整 / 渲染器忽略 `viewportF`）⇒ **5 条指定断言报红** → 逐字节还原后回绿；含两处"半吊子尝试"的实测留痕） |
| `B7a2C-*` | **B7a-2 C 段（2026-10-22）**：`B7a2C-gates-20261022-final/`（十一支判定表 + `render/B7a2C-refraction-{before,after,edge-4x}.png`；`material/` 32/0）· `B7a2C-gates-20261022-final.log`（汇总 exit）· `B7a2C-live-20261022.log`（真机：裁剪区域 303×298 仍启用折射场）· `B7a2C-dump-20261022/`（真实抓帧 + 真实渲染的 275×275 对照图）· `B7a2C-parity-20261022/`（Apple 原型受控 A/B + liquid-gl 宽折射带） |
| `B7a2B-*` | **B7a-2 B 段（2026-10-22）**：`B7a2B-regression-*`（十一支全绿；1253 轮含复检修复）· `B7a2B-material-report-*`（13/0，三尺寸耗时）· `B7a2B-render-report-*`（106/0，含背板合成断言）· `B7a2B-material-gate0-*` + `B7a2B-material-break-*`（阈值改 0ms ⇒ 报红）· `B7a2B-feed-smoke-*`（订阅→帧泵→首帧背板） |
| `B7a2A-*` | **B7a-2 A 段（2026-10-21）**：`B7a2A-regression-*`（十支门禁全绿：render 100 / capture 29）· `B7a2A-capture-report-*`（含分层窗 WDA 9216→0）· `B7a2A-render-gate0-*` + `B7a2A-render-break-*`（顶缘高光断言破坏后 6 条报红） |
| `B7a1-*` | **B7a-1 · 抓帧常驻化（2026-10-21）**：`B7a1-capture-report-*`（判定表 **27/0**：S1 成本拆分 / 限频上限 / 自反馈 A/B / `ACCESS_LOST` 重建 / 跨屏纯函数 / 空闲 CPU）· `B7a1-capture-long-*`（16.7s CPU/WS 采样，活跃 3.27% / 空闲 0.00%）· `B7a1-capture-gate0-*` + `B7a1-capture-break-*`（**门禁 0**：成本阈值改 0ms ⇒ 指定断言报红）· `B7a1-regression-*`（既有九支 + capture 全绿） |
| `B6-*` / `B6b-*` | **B6 持久化与多文件夹（2026-10-21）**：`B6-gates-*`（八支门禁）· `B6-gate0-*`（三支 break 均 exit=2）· `B6-bench-*`（A4 两工况）· `B6-recheck-*`（独立复检的破坏覆盖）。**B6b 设置面板（2026-10-21）**：`B6b-gates-*`（九支门禁 + settings-break，全绿）· `B6b-test-settings-*`（判定表 57/0，含 2 条接线层断言）· `B6b-settings-{96,144}dpi.png`（面板自证图）· `B6b-gate0-dispatch-*`（删 `case kPanelMenuSettings` ⇒ 报红 → 还原 + 重编 ⇒ 回绿；含"Copy-Item 旧 mtime 漏编"的留痕）· `B6b-bench-*`（A4 复测）· `B6b-build-warnings-*`（门禁 #1：全清重建 0 warning / 0 error） |
| `B5-*` | **B5 · 拖放与排序（2026-10-17）**：`B5-recheck-breaks-*`（**独立复检的破坏点覆盖**：6 个破坏点各自被指定门禁抓到 + 还原后回绿 = PROOF PASS）；门禁逐轮日志沿用 `ANIM-scale-gate-b5*` 前缀 |
| `shots` | B1 验收截图（部分因环境限制如实 SKIP） |
| `D74-visible-20261025-live-glass.png` | **D74 可见性实拍（2026-10-25）**：`--dump-widget` 先显示窗口再 BitBlt，面板出现在截图里（证明产品未使用 `WDA_EXCLUDEFROMCAPTURE`）；该图也用于回归“窗口能被抓屏拍到” |
| `AUDIT-ui-20261022` | **UI/动画实机审计（2026-10-22）**：`live/` 抓帧 · `dump/` · `layout/` · `material/` · `settings/` · `widget/` · `render/` 七组判定与截图；结论见 [UI 与动画审计](MacFolder-UI与动画审计-20261022-v1.md) |
| `B4k-align` | **B4k 桌面网格对齐（2026-10-15）**：`grid-overlay`（真渲染帧叠桌面格线）· `desktop-physical` · `before-block-at-cell-topleft` |
| `B7c-morph-*` | **B7c 形变模型对照（2026-10-15）**：`B7c-morph-scale-models`（三种缩放模型）· `B7c-morph-container`（容器 vs 内容）· `B7c-morph-single-content`（单趟内容）逐 progress 出图 |
| `ios26-glass-20261022` | **iOS 26 玻璃真机对照（2026-10-22）**：3×3 / 收起态（12 项）截图 + `B7a2C-parity-apple` / `B7a2C-community-refraction` 受控 A/B |
| `dump-check` | **`--dump-widget` 出图核对**：`widget-backdrop.png` / `widget-nobackdrop.png`（真实抓帧 + 真实渲染） |
| `B7a2C-parity-gates-20261022` | **B7a2C 对齐轮十一支门禁原始判定表**（与 `B7a2C-gates-*-final` 同一套门禁的另一轮） |

> **`*-break-out` 不是废料**：它们是**门禁 0 的证据本体**（证明夹具真能报红），**不得删除**。

## 6. 我该看哪份？（按任务查）

| 我要做的事 | 先读 |
|---|---|
| 改产品代码 | 设计 **v6** 对应章节 + 该批的**批次卡片**（批次计划 v8 §B.4） |
| 加一个新功能/新批次 | 批次计划 v8 §F.1 变更流程 → **升版**（不就地改）+ 本索引同步 |
| 查某个行为"为什么这样" | [decisions-v4](decisions-v4.md) → [decisions-v3](decisions-v3.md) → [known-issues](known-issues.md) |
| 查还剩多少活 | [current-status.md](current-status.md)（[MacFolder-优化清单-v2](MacFolder-优化清单-v2.md) 仅作 2026-10 历史快照） |
| 交接/新会话冷启动 | [AGENTS.md](../AGENTS.md) → [README.md](../README.md) → [current-status.md](current-status.md) → **本文** |

---

*本文件由 2026-10-14「项目文件整理」产出（用户确认走"安全清理 + 新建索引"档）。*
