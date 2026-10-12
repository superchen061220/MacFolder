# Windows 桌面「程序文件夹」（macOS 风格）设计 · v4

| 项 | 值 |
|---|---|
| 版本 | **v4**（＝ v3 全文 + **R6 设计审查轮的 settings schema 补全（KI-038）与产品端 C++ 红线入附录 C.2**；取代 v3） |
| 日期 | 2026-10-12 |
| 状态 | **设计已定稿**（[decisions.md](decisions.md) **D1–D20 全部有结论**，2026-10-11 按推荐默认闭合）**—— 尚未编写任何代码**；本版补 R6 审查发现的 schema 缺口 |
| 取代 | `Windows桌面程序文件夹-设计-v3.md`（**保留可回溯**；再早的 v2 已于 2026-10-11 按用户指示删除，回溯 `git show v0.3-design-fixed:docs/Windows桌面程序文件夹-设计-v2.md`）；v1 已于 R0 删除 |
| 关联 | [MacFolder-UI样式与交互-v3.md](MacFolder-UI样式与交互-v3.md) · [MacFolder-工作流程与批次计划-v4.md](MacFolder-工作流程与批次计划-v4.md) · [液态玻璃原生落地路径备忘-v1.md](液态玻璃原生落地路径备忘-v1.md) · [decisions.md](decisions.md) · [known-issues.md](known-issues.md) · [MacFolder-功能增量建议-v2.md](MacFolder-功能增量建议-v2.md) |
| 目标平台 | Windows 10 22H2 / Windows 11 x64（本机实测 Windows 11 Pro for Workstations 25H2, build 26220.9606） |
| 选定路线 | **全新自研**（不使用 GPL / 无许可证项目的代码） |
| 选定技术栈 | **C++ / Win32 + Direct2D + DirectWrite + WIC** |
| 交付形态 | 免安装单文件 `MacFolder.exe`（可选安装器） |
| 许可证建议 | MIT（自研，可自证清白） |

> **v4 相对 v3 的修订（来源：R6 设计审查轮 [设计方案审查-R6-v1.md](设计方案审查-R6-v1.md)；只改契约与规格，不删设计内容）**
> ① **§7.1 `settings` 补齐 5 个字段**（KI-038）：新增 `collapseAfterLaunch`（**D20 的落点位，v3 漏写**）、`grid`（新建文件夹默认值）、`coexistWarn`（F20 缓议预留，**写而不读**），
> 并把 `glassStrength` 的单位口径定死（**schema 存 0–1、UI 滑块 0–100、换算只发生在 UI 层**）；逐字段给出**默认值 + 单位 + 与每文件夹字段的关系**；
> ② **新增附录 C.2「产品端 C++ 编码红线」**（KI-037）：把只读审查报告 [代码审查-性能与安全-v1.md](代码审查-性能与安全-v1.md) §4 的 8 条并入设计正文 —— 该报告此前**未登记、未排期**，
> 而 B1 即将开始写代码，红线必须在动工前在位；
> ③ **§6.2 探针输出项分组**（KI-043）：把 `--probe-desktop-layer` 的 6 项实验拆为「机器可判 / 人工可判」两组，并把 `--probe-glass-chain` 的极值尺寸补第三个 **580×492**（含 bezelWidth 余量，KI-042）；
> ④ **§7.9 拖出/撤销边界语义**（KI-040）：明确拖出 effect 的三种取值、还原前的目标存在性检查、以及「拖出后面板条目保留 + owned 副本保留」的口径；
> ⑤ **§3 面板右键菜单清单冻结**（KI-039）：与 [UI-v3 §5](MacFolder-UI样式与交互-v3.md) 对齐为同一份项数，剔除随 F16 缓议的"换图标"，补回"打开数据文件夹 / 重命名"并给它们派批次。
>
> **F 项自身的范围与时间盒归 [批次计划-v4](MacFolder-工作流程与批次计划-v4.md) 管辖**；本版只在契约层补齐。

> **v3 相对 v2 的修订（来源：功能设计审查报告 `MacFolder-功能设计审查-2026-10-11.md`，25 项 FD + 6 项 P3；只改契约与规格，不删设计内容）**
> ① **§7.1 ConfigStore schema 重构**（FD-01/FD-06/FD-13）：每显示器位置改 `positions: {}` 映射、`appearance` 收敛为每文件夹仅 `grid`、新增全局 `settings` 对象；
> ② **§3 交互规格**补齐：修饰键矩阵（FD-02）、拖入/导入源文件处置（FD-03/FD-19）、满员翻页交互与键盘分页（FD-09/FD-12）、收起态图标右键（FD-17）、微预览选取规则（FD-25）、启动后收起默认值（FD-08）；
> ③ **§7.3/§7.9/§7.10** 补"移除引用"实现项、拖入处置语义、托盘菜单补齐"关于"（FD-04/FD-20）；
> ④ **§2 验收表**新增 A21–A23（键盘分页 / 高对比度 / 多选），A20 口径修正（FD-12/FD-18/FD-22/FD-04）。

> **v2 相对 v1 的更正（沿用；只改事实与契约，不删设计内容）**
> ① §2 标题去掉"可机器验证"；**A1** 验证方式改为程序内 API（不注入输入）；**A3** 口径统一为 ≥95% 帧 ≤16.7ms 且 P99 ≤20ms；新增 **A11（拖出/内部排序）** 与 **A12（每显示器独立位置）**；
> ② §3/§4 圆角 22/28 → **24/30**、展开 260ms → **300ms**、悬停 80ms → **90ms**，并改指 **UI 规格 §1/§3.1/§3.2** 为唯一有效口径（v1 的取代标注曾指错章节，且把 v1 旧值写成 v2 新值）；
> ③ §4 **删除"可选系统亚克力 / DWM backdrop"**（[备忘 §4](液态玻璃原生落地路径备忘-v1.md) 已否定），材质口径改为"**保底自绘必做 + 真折射为目标**"；
> ④ §6.2/§9 证据命名统一为 `B1-*`，并把**四支探针**（desktop-layer / duplication / dwm-backdrop / glass-chain）写进 M1/B1 范围；
> ⑤ §8 删除与"零第三方依赖"自相矛盾的 vendored 条目；`tools/` 改为已落地的三支脚本（`env-check` / `regression` / `prove-gate-can-fail`）+ B4 产出的 `bench.ps1`；
> ⑥ §11 的 8 项开放问题并入 [decisions.md](decisions.md)（D1–D8），并新增 D9–D13。

---

## 1. 目标与非目标

### 1.1 目标

在 Windows 桌面上创建**若干「程序文件夹」**，行为对齐 macOS：

1. 常态是**一个文件夹图标**，像原生桌面图标一样**沉在普通窗口之下、壁纸之上**；
2. **单击展开**成圆角网格面板（Launchpad 文件夹观感），**再点收起**；
3. 网格里**单击任意项直接启动**（.lnk / .exe / .url / 文档 / UWP 应用）；
4. 可以把桌面上的快捷方式**拖进去**、从面板里**拖出来**、面板内**拖动排序**；
5. 位置、内容、外观**重启后保持不变**；
6. 界面中文优先，中文/emoji/超长文件名正常。

### 1.2 非目标（明确不做）

- 不做完整 shell 替换（如 Cairo 那种接管桌面/任务栏）；
- 不做文件管理器、不做文件搜索、不做图片/视频预览；
- **不 hook Explorer 的桌面图标列表**（`SysListView32`）、不动用户现有桌面图标；
- 不做云同步/备份/账号；
- **不使用全局键鼠钩子**（`WH_MOUSE_LL`/`WH_KEYBOARD_LL`）——本机明确禁止向桌面注入输入；
- 不修改其他进程的窗口（`SetWindowPos` 只作用于本程序自己的窗口）；
- 未经用户同意不写自启动项、不改系统设置。

---

## 2. 需求 → 验收标准（逐条可验证；标注【人工】的项需人眼/手感确认）

| # | 验收标准 | 验证方式 |
|---|---|---|
| A1 | 单击启动成功率 100%，启动后无残留子进程 | `--test-launch` **程序内 API** 连续调用 100 次 + 进程快照对比（**不注入真实输入**，见附录 C） |
| A2 | 拖入 `.lnk` 后 ≤300ms 出现在面板并已落盘 | 拖放脚本 + 计时日志 |
| A3 | 展开/收起动画 ≥95% 帧 ≤16.7ms 且 P99 ≤20ms（无可感卡顿） | 帧时日志（`tools/bench.ps1`，B4 产出） |
| A4 | 空闲 CPU < 0.5%、工作集 < 40MB（3 个文件夹、共 30 项） | 任务管理器 / `Get-Process` 采样 5 分钟 |
| A5 | 强杀进程后重启，位置与内容零丢失 | `taskkill /F` 后重启，配置比对 |
| A6 | 125% / 150% / 200% 缩放 + 双屏 + 主副屏切换不错位、不模糊 | **【人工】** 手动 + 截图比对 |
| A7 | 目标被删除的条目灰显、可提示、不崩溃 | 删除被引用文件后观察 |
| A8 | 中文、emoji、45 字超长名显示正常（截断 + tooltip；截断策略见 [decisions.md](decisions.md) D5） | 构造用例文件夹 |
| A9 | Win+D（显示桌面）、全屏独占游戏、UAC 弹窗后能正确隐藏与恢复 | **【人工】** 逐项手动验证 + 日志 |
| A10 | 卸载/退出后无残留：HKCU Run、`%APPDATA%`、托盘项全部干净 | 卸载脚本 + 注册表/文件系统检查（**首次通过批次 = B8**；自启项由 B6 建立）。**便携模式下程序目录是数据本体，不算残留**（见 A19 与 [decisions](decisions.md) D14） |
| **A11** | **拖出到资源管理器 + 面板内拖动排序 50 次零丢失，顺序落盘正确** | 程序化 OLE 拖放 + 顺序校验（批次 B5） |
| **A12** | **每个显示器独立记忆位置；拔插 / 换主屏后窗口回收到可见区域** | 拔插 / 换主屏后位置校验（批次 B4）；存储结构见 §7.1 `positions` 映射 |
| **A21** | **键盘可完整操作：`1–9` 启动当前页第 N 项、`PageUp`/`PageDown`（或 `←`/`→`）翻页、`Enter` 启动聚焦项** | 合成键盘事件用例 + 启动计数（批次 B4；来源 FD-12） |
| **A22** | **高对比度模式下条目与文字仍可辨（不依赖玻璃折射即可读）** | Windows 高对比度主题下截图比对（批次 B7b；兑现 KI-017，来源 FD-18/F-18） |
| **A23** | **多选与批量操作：框选 / `Ctrl` 多选后批量拖出与批量移除，零丢失且落盘正确** | 程序化 OLE 拖放 N 项 + 配置比对（批次 B5；**仅当 F4 被采纳后生效**，来源 FD-02） |

---

## 3. 交互规格

| 场景 | 规格 |
|---|---|
| 常态外观 | 96×96 DIP 圆角方形（**圆角半径 24 DIP**，v2 值），内部 3×3 **内容微预览**（各 24 DIP） |
| **微预览选取（v3 新增，FD-25）** | 显示**当前排序下的前 9 项**（顺序与展开后的第 1 页一致）；**第 10 项起**在微预览右下角显示 **`9+` 角标**（15 DIP，样式同失效徽标但用 `--glass-line` 底色、深色 `9+` 字形）；空文件夹不显示角标。若 F9（收起态显示文件夹名）被采纳，名称显示在图标下方，不与角标重叠 |
| Z 序 | 普通窗口之下、壁纸之上；不占 Alt+Tab；不出现在任务栏 |
| 展开 | 单击图标 → **300ms** 弹性动画展开网格；图标锚点保持不动，网格**向下**（可配向右，见 [decisions.md](decisions.md) D1）生长 |
| 收起 | 单击图标 / 单击面板外 / 按 `Esc` / 启动成功后（**默认不收起**，见 [decisions.md](decisions.md) D20） |
| 网格 | 默认 3×3，可配 3×3 / 4×4 / 5×4（默认值见 [decisions.md](decisions.md) D2）；格子 92×92 DIP（图标 48 + 名称一行/两行） |
| 启动 | **单击**即启动；`Shift` 单击 = 以管理员身份运行（弹 UAC）；`Ctrl` 单击 = 多选（**预留**，见下方"修饰键矩阵"） |
| **修饰键矩阵（v3 新增，FD-02）** | **唯一口径**，消除"同一修饰键两个含义"的冲突：<br>· `Shift` + 单击 = **以管理员身份运行**（不变）；<br>· `Ctrl` + 单击 = **多选**（**仅当 F4 被采纳后启用**）；<br>· **F4 未采纳期间**，`Ctrl` + 单击 = 打开所在文件夹（v2 行为，保持可用）；<br>· **F4 被采纳后**，"打开所在文件夹" 改由**条目级右键菜单**提供（F2/D16 已含该项，F2 已采纳，见 [decisions](decisions.md) D16），`Ctrl` 完整让位给多选；<br>· 框选 = 在面板空白处按下并拖拽（同样仅 F4 采纳后启用）。<br>**切换点写在 B5 批次卡**：若 F4 采纳，B5 实现时一并改修饰键并同步本节；若不采纳，本节保持现状不动 |
| 满员 | 超过容量 → **分页**（底部小圆点，Mac 风格）**为默认且唯一形态**（v3 定案，FD-09；不再保留"可选滚动模式"作为并行选项）。**翻页交互**：① 滚轮（纵向滚轮 = 翻页）；② 单击底部圆点跳页；③ 键盘 `PageUp`/`PageDown` 或 `←`/`→`（见下"键盘"行）；④ 悬停面板左/右缘 300ms 显示翻页箭头（可选）。翻页动画 220ms |
| 拖入 | 资源管理器拖文件到图标或面板 → 加入（拖到已有条目上 = 插入到该位置）。**源文件处置（v3 定案，FD-03/FD-19）**：一律 **复制进 `owned` 数据目录并创建条目，桌面原件保留不动**（与 §1.2 非目标"不动用户现有桌面图标"一致）；唯一例外是 `.exe` —— 按 §7.9 **创建指向它的条目，不复制实体**（避免大文件搬运）。**不提供"移动"选项** |
| 拖出 | 面板内条目拖到桌面/资源管理器 = 复制出去（`.lnk` 则移动并提示）。**该"移动"属于拖出手势语义，不是"破坏性删除按钮"** —— 必须实现（A11），且计入撤销栈（见 [decisions](decisions.md) D17 与 B5 卡片） |
| 排序 | 面板内拖动排序，写入配置；右键可切"按名称 / 自定义 / 最近使用" |
| 右键菜单（面板） | 展开/收起 · 新建程序文件夹 · 重命名 · 排序方式 · 打开数据文件夹 · 设置 · 退出（**7 项，v4 冻结，见下方说明**） |
| **右键菜单（收起态图标）** | **v3 新增（FD-17）**：收起态图标**响应右键**，弹出与面板同源的菜单，**至少保证"新建程序文件夹 / 设置 / 退出"三项可用**（展开/收起项在收起态显示为"展开"）。理由：新用户（或 F10 首次引导被砍时）不至于只剩"先左键展开再右键"这一条路径 |
| **右键菜单（条目）** | **v3 新增（FD-02/FD-14，D16）**：重命名 / 移除引用 / 打开所在目录 / 复制路径 / 以管理员运行 / 属性；**不含"删除实体文件"**。"移除引用"计入撤销栈 |
| 空态 | 空文件夹展开显示虚线空槽 + "把快捷方式拖进来"提示 |
| 坏条目 | 灰显 + tooltip 显示原路径；点击弹出「目标已丢失：是否移除？」→ 确认后**移除引用**（不删实体文件），**可 `Ctrl+Z` 还原**（FD-14） |
| 键盘 | `Esc` 收起；展开后 `1–9` 启动**当前页**第 N 项；**`PageUp`/`PageDown`（或 `←`/`→`）翻页**；**`Enter` 启动当前聚焦项**；`Tab` 切换焦点（**B7b 起必做**，兑现 KI-017/A20）。**v3 新增（FD-12）**：4×4 / 5×4 多页时 `1–9` **只对应当前页**，跨页靠翻页键 |
| **边缘避让 / clamp（v3 新增，FD-15）** | **完整矩阵**（D1 只解决"上→下翻转"，本行动作是其超集）：<br>① **四边**：面板任一边超出显示器工作区 → 该边向内 clamp，**面板整体保持完整可见**（宁可偏离图标锚点也不越界）；<br>② **任务栏**：以**显示器工作区**（`SPI_GETWORKAREA` / `MONITORINFO.rcWork`）而非全屏矩形为界，任务栏在任一边均按①处理；<br>③ **展开方向**：`down` 下方空间不足 → 翻转 `up`；`right` 右侧空间不足 → 左对齐改右对齐；**翻转后仍需按①②clamp**；<br>④ **翻转/避让后与图标重叠**：允许（Mac 同款），但**面板不得覆盖图标所在格**，必要时整体偏移 8 DIP；<br>⑤ **多屏边界**：按**面板所属显示器**的工作区 clamp，不跨屏避让；显示器拔插后按 §7.1 `positions` 回收到主屏可见区域。<br>验收 = **A18 截图矩阵**（四边 × 任务栏四位置 × 两展开方向） |
| 多实例 | 1 个进程托管 N 个文件夹；托盘图标提供总开关；可选开机自启（**默认关**） |
| 多屏 | 每个显示器独立记忆位置（存储结构见 §7.1 `positions` 映射，FD-01）；显示器拔插后位置校正回可见区域 |
| **首次运行引导（v3 补充，FD-18）** | F10 采纳后的形态（B6 施工依据）：**首启检测到零文件夹** → 显示**浅引导卡**（非全屏模态），三步文案：① 从桌面拖入快捷方式 ② 右键新建程序文件夹 ③ （若 D15 采纳）`Ctrl+Alt+Space` 呼出；提供**"跳过"**按钮，跳过后不再自动弹出（写入全局 `settings.onboardingDone`）。**若 F10 被砍**，则收起态图标右键（本表上一行，FD-17）为**必要补偿**，二者至少保一个 |

> **右键菜单清单冻结（v4 新增 · KI-039 的唯一口径）**
>
> v3 的本表写 8 项（含"换图标"）、[UI-v3 §5](MacFolder-UI样式与交互-v3.md) 写 5 项、[批次计划-v4 B6](MacFolder-工作流程与批次计划-v4.md) 只列了托盘 6 项 ——
> **三处不一致，照哪一份施工都会错**。本版冻结如下：
>
> | 菜单 | 项数 | 项序（→ 为分隔线） | 实现批次 |
> |---|---|---|---|
> | **面板右键** | **7** | 展开/收起 → 新建程序文件夹 → 重命名 → 排序方式 → 打开数据文件夹 → 设置 → 退出 | B5（菜单框架）+ B6（新建/重命名/打开数据文件夹） |
> | **收起态图标右键** | 同面板（**同源**） | 同上，但首项显示"**展开**" | B5 |
> | **条目右键** | 6 | 打开所在目录 / 以管理员身份运行 / 复制路径 → 重命名 / 属性 → 移除引用 | B5（口径见 [UI-v3 §11.1](MacFolder-UI样式与交互-v3.md) 与 D16） |
> | **托盘** | 6 | 显示全部 / 隐藏全部 / 新建文件夹 / 设置 / 关于 / 退出 | B6（B1 先出托盘图标与"退出"） |
>
> **两条剔除/补齐说明**：
> ① **剔除"换图标"** —— 它对应 **F16（缓议，未进时间盒）**。v3 把它写进菜单等于承诺了一个没排期的功能；本版移除，F16 采纳时随 §3 一并恢复。
> ② **补齐"打开数据文件夹"与"重命名"** —— 二者在 v3 菜单里出现却**无实现项、无批次**（"重命名文件夹"还牵涉 `name` 变更要不要动 `positions` 键：
> **不需要** —— `positions` 的键是 `\\.\DISPLAY1` 这类**设备名**，与文件夹名无关；这一点写明，实现者才敢改）。
>
> **文案统一**：全库一律用「**新建程序文件夹**」（v3 曾混用"添加新文件夹"）。本地化字符串表以本表为唯一真源。

---

## 4. 视觉规格（Mac 观感）

| 元素 | 规格 |
|---|---|
| 图标底 | ~~圆角 22%、填充 `#FFFFFF` 12% 或深色 `#1C1C1E` 82%、1px 内描边 8% 白~~ → **已作废，见下方取代说明** |
| 阴影 | 双层：0/2/6 blur 20% + 0/8/24 blur 25% |
| 面板底 | **圆角 30 DIP** + **1px `rgba(255,255,255,.34)` 亮边** + 顶缘高光 inset + 底缘暗边；材质见 [UI 规格 v3 §2/§4](MacFolder-UI样式与交互-v3.md)（液态玻璃） |

> **⚠ 本节的 v1 旧值已被取代（本条为 v2 修正版；v1 的旧标注曾指错章节、且把 v1 旧值写成 v2 新值）**
> 唯一有效口径 = [MacFolder-UI样式与交互-v3.md](MacFolder-UI样式与交互-v3.md) 的 **§1 变更对照表 / §3.1 玻璃材质 tokens / §3.2 v1 颜色项的去向 / §2 物理参数表**：
> - **图标底**：v2 §3.2 的结论是"**条目图标用条目自带色，图标本体不上玻璃**"；此处的灰渐变 `rgba(88,88,92,.86) → rgba(44,44,48,.86)` 是 **v1 的值**，不是 v2 的值。
> - **面板描边**：v1 的 `1px rgba(255,255,255,.10)` 在 v2 提亮为 **`--glass-line = rgba(255,255,255,.34)`**；"无边框"作废。
> - **圆角 / 动效**：`tile-radius` 22 → **24**、`panel-radius` 28 → **30**；展开 **260ms → 300ms**；悬停 **80ms → 90ms**。
> - **DWM backdrop / 系统亚克力**：在桌面层挂件上**不成立**（挂件背后只有壁纸，没有"窗口背景"可供 DWM 模糊）——见 [备忘 §4](液态玻璃原生落地路径备忘-v1.md)。**该选项已从 B7/B7a 范围删除。**

| 材质 | **保底（必做）**：自绘 α 混合 + 亮边 + 镜面高光（不依赖抓帧）；**目标**：DXGI 桌面复制抓帧 + D2D 效果链（`GaussianBlur` / `DisplacementMap` / `Saturation` / `Blend`），是否进 B7a 由 B1 探针结论决定（见 [decisions.md](decisions.md) D13） |
| 图标 | 256px 提取后缩放到 48 DIP 显示，Lanczos/高质量缩放 |
| 名称 | DirectWrite，Segoe UI Variable / 微软雅黑 UI，11 DIP，白色或深色 + 1px 描边保证可读 |
| 展开动画 | **300ms**，`cubic-bezier(0.16, 1, 0.3, 1)`（近似弹簧），透明度 0→1、缩放 0.92→1 |
| 悬停 | 玻璃高光：内高光 `inset 0 1px 0 rgba(255,255,255,.16)` + 7% 描边，**90ms**（v2 起不叠半透明底，避免"玻璃叠玻璃"） |
| 主题 | 深色/浅色/跟随系统（`AppsUseLightTheme` 注册表读取） |
| 语言 | 简体中文 + 英文（字符串表，`assets/strings.zh-CN.json`） |

---

## 5. 总体架构

```
MacFolder.exe（单实例，托盘常驻）
├── App                     启动、命令行、单实例、生命周期、DPI 感知
├── ConfigStore             %APPDATA%\MacFolder\folders.json（原子写 + 备份 + 迁移）
├── IconService             IShellItemImageFactory → PNG 缓存（含 DPI 变体）
├── ShortcutService         IShellLinkW / IPersistFile（解析名称/参数/工作目录/图标）
├── LaunchService           ShellExecuteEx（含 UWP、管理员、带参、失败处理）
├── ShellObserver           ReadDirectoryChangesW / SHChangeNotify 监听 → 局部刷新（去抖 300ms）
├── TrayHost                Shell_NotifyIcon（菜单、提示、退出）
└── FolderWidget × N        每个程序文件夹一个无边框分层窗口
    ├── DesktopLayer        Z 序钉底（见 §6）
    ├── Renderer            D2D/DWrite 渲染（圆角、阴影、模糊、文字）
    ├── LayoutEngine        网格/分页/间距/DPI 换算
    ├── Animator            帧驱动动画（展开/收起/悬停/分页）
    ├── InputRouter         单击/双击/右键/滚轮/键盘
    └── DropTarget          IDropTarget 拖入 + IDataObject 拖出 + 内部排序
```

### 5.1 线程模型

- **UI 线程**：窗口消息 + 渲染（D2D 单线程即可，避免跨线程资源争用）。
- **Worker 线程池**：图标提取（COM，`CoInitializeEx(APARTMENTTHREADED)`）、`.lnk` 解析、目录枚举、配置落盘（写临时文件 + `ReplaceFile`）。
- 渲染节奏：展开期间用 `DwmFlush()` 对齐 vblank 驱动；静止时完全不重绘（0% 空闲 GPU/CPU）。

### 5.2 消息流（单击启动）

```
WM_LBUTTONUP → InputRouter 命中测试 → LaunchService.Launch(item)
   → ShellExecuteEx(SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_INVOKEIDLIST)
   → 成功：默认不收起（D20）；可配 Animator.Collapse()  失败：Toast + 定位到所在文件夹
```

> **v3 变更（FD-08）**：v2 此行写死"成功 → `Animator.Collapse()`"，但 §3 的收起行写"启动成功后（**可配**）"，且 D 表**无任何决策定义默认值** —— Animator 无法确定行为。现按 [decisions](decisions.md) **D20** 定为**默认不收起**（连续启动更顺），设置面板提供"启动后收起"开关（UI 规格 §5 行为组）。

---

## 6. 桌面层 Z 序方案（本项目最关键的技术风险）

### 6.1 三层阶梯（按优先级实测）

| 方案 | 做法 | 适用/风险 |
|---|---|---|
| **L1（首选）** | `FindWindow("Progman")` → 向 Progman 发 `0x052C` 促使生成 `WorkerW` → 找到承载 `SHELLDLL_DefView` 的 WorkerW → `SetParent(我们的窗口, 相邻 WorkerW)` | 最贴近原生桌面：随"显示桌面"一起开关；**Win11 24H2+ 结构有变动，必须实测** |
| **L2（回退）** | 不改变父子关系，用 `WM_WINDOWPOSCHANGING` 拦截把自己压到 `HWND_BOTTOM`，并在 shell 事件后重新压底 | 稳定但"显示桌面"时表现需单独处理 |
| **L3（兜底）** | 窗口始终置底 + 全屏检测（`SHQueryUserNotificationState`）时隐藏 | 最简单，观感略逊 |

### 6.2 B1 决定性实验（必须先做，产出证据）

`MacFolder.exe` 需输出并落盘**四支探针**：`--probe-desktop-layer`（本节 1–6 项，v4 起按下方"两组"分组）、`--probe-duplication`（抓帧成功率 / 目标格式 / 每帧 `AcquireNextFrame` 延迟 / 多屏与 HDR 返回值 / `WDA_EXCLUDEFROMCAPTURE` 自反馈）、`--probe-dwm-backdrop`（把"桌面层挂件上 DWM backdrop 不生效"从【推断】升为实测）、`--probe-glass-chain`（**三个尺寸**：96×96、524×436、**580×492**，各跑一次完整 D2D 效果链并计时）。

> **v4 补充（KI-042）**：`--probe-glass-chain` 增加第三个极值 **580×492**。
> 理由：前两个尺寸是"玻璃体"本身，而 B7a 真实抓帧要按 `CopySubresourceRegion` 取「包围盒 **+ bezelWidth 余量**」（[备忘 §5 风险 7](液态玻璃原生落地路径备忘-v1.md)）。
> `bezelWidth` 最大 28 DIP（[UI-v3 §5](MacFolder-UI样式与交互-v3.md) 滑块域 `bMax=28`）→ 真实最大拷贝区 = `524+2×28 × 436+2×28 = 580×492`。
> **后者才是 B7a 的最大开销点**，不测它则"能否进 60fps 预算"的判据不完整。
> 实现建议：输出一张「尺寸 × 单帧耗时」小表（可按 `bezelWidth` 参数化），而不是只打两个数。

`--probe-desktop-layer` 的输出项（**v4 起分两组**，KI-043）：

> **为什么分组**：原 6 项里第 3/4/5 项**无法程序自动判定** —— 要么需要人看，要么需要真实键鼠操作（而[附录 C](#附录-c--禁止事项编码阶段的硬约束) 第 1 条**禁止注入输入**）。
> 不分组会导致"B1 验收 = 探针数据齐全"（自动可判）与"B1 结论 = 拍板 L1/L2/L3"（人工可判）混为一谈，
> 而 **A9 的首次通过批次正是 B1** —— B1 停等点要看的东西，有相当部分 B1 自己给不出。分组让两边都明确。

**A 组 · 机器可判（探针自动输出，无需你在场）**

1. 枚举 `Progman` / `WorkerW` / `SHELLDLL_DefView` 的句柄、类名、父子关系、`WS_EX_*` 样式；
2. 尝试 L1 `SetParent`，记录返回值与 `GetLastError()`；
3. 挂载后**间接**判定三项（不注入输入）：
   - **Alt+Tab 不含本窗口**：枚举顶层窗口 + `IsWindowVisible` + `DwmGetWindowAttribute(DWMWA_CLOAKED)`，确认本窗口不在"可切换到"集合；
   - **任务栏不出现**：`SHAppBarMessage(ABM_GETTASKBARPOS)` 取任务栏矩形，断言与本窗口矩形**不相交**（任务栏在任意一边）；
   - **被最大化普通窗口覆盖**：`GetWindowRect` 比较，断言本窗口矩形被对方**完全包含**；
4. 打开一个最大化的普通窗口，检查本窗口是否被覆盖（正确行为：被覆盖）；
5. 挂载后 `GetWindowLongPtr(GWL_EXSTYLE)` / `GetAncestor(GA_PARENT)` 验证层级符合 L1 预期。

**B 组 · 人工可判（你在场看，探针只负责记录与截图）**

6. `Win+D`（显示桌面）后是否随桌面一起隐藏/恢复；
7. 打开全屏独占应用，检查是否被遮挡或闪烁；
8. 多显示器 + 150% 缩放下的观感与层级（本机当前单屏，多屏项记为"未测/待多屏环境"而非"通过"）。

产物：`docs/evidence/B1-desktop-layer-<yyyyMMdd-HHmm>.log`（其余三支同理：`B1-duplication-*` / `B1-dwm-backdrop-*` / `B1-glass-chain-*`）+ 截图。
**A 组全过 + B 组你给结论 → 才判定 L1 通过；否则按 L2 设计。** B 组未测项必须显式写"未测"，**不得留空或写"通过"**。

---

## 7. 关键模块设计

### 7.1 ConfigStore

```jsonc
// %APPDATA%\MacFolder\folders.json   （schema 2；v3 重构，v4 补齐 settings 全字段，见下方"settings 字段表"）
{
  "schema": 2,
  "settings": {                      // ← v3 新增全局设置（FD-13）；v4 补齐 5 字段（KI-038）
    "theme": "auto",                 //   深色 / 浅色 / 跟随系统（D7：只认全局）
    "glassStrength": 0.5,            //   折射强度，**0–1 归一化**（UI 滑块 0–100；换算只发生在 UI 层）
    "expand": "down",                //   全局展开方向（每文件夹可覆盖，见下）
    "grid": "3x3",                   //   v4 新增：**仅作新建文件夹的默认值**（D2）；不改变既有文件夹
    "collapseAfterLaunch": false,    //   v4 新增：启动成功后是否收起（**D20 = 默认不收起**）
    "hotkey": "Ctrl+Alt+Space",      //   F1 全局热键（D15）
    "coexistWarn": true,             //   v4 新增：同类工具共存提示（**F20 缓议 → 写而不读**）
    "portable": false,               //   F13 便携模式（D14，缓议 → 写而不读）；true 时数据根 = exe 同目录
    "onboardingDone": false,         //   F10 首次引导是否已跳过/完成（缓议 → 写而不读）
    "autostart": false               //   开机自启（D4，默认关，开启需单独同意）
  },
  "folders": [
    {
      "id": "g-01",
      "name": "游戏",
      "positions": {                 // ← v3 重构：每显示器独立位置（FD-01）
        "\\\\.\\DISPLAY1": { "x": 120, "y": 640 },
        "\\\\.\\DISPLAY2": { "x": 40,  "y": 200 }
      },
      "lastMonitor": "\\\\.\\DISPLAY1",   // 缺省/新显示器时回落到这一份
      "appearance": { "grid": "3x3", "expand": "down" },  // ← v3 收敛：仅 grid/expand 可按文件夹覆盖（FD-06）
      "source": { "mode": "owned", "path": "C:\\Users\\19155\\Desktop\\.macfolder\\g-01" },
      "items": [
        { "path": "C:\\ProgramData\\...\\Steam.lnk", "order": 0, "display": "", "icon": "" }
      ]
    }
  ]
}
```

#### 7.1.1 `settings` 字段表（v4 新增 · KI-038 的唯一口径）

> **为什么补**：v3 的 schema 注释只列了 7 个字段，而 [UI-v3 §5.1](MacFolder-UI样式与交互-v3.md) 的设置面板有 **9 行**落盘字段、[decisions.md](decisions.md) 的 D20 又定了"启动后收起"开关 ——
> `collapseAfterLaunch` / `grid` / `coexistWarn` **三处有 UI、有决策、却没有 schema 字段**。B6 施工时按 schema 做会发现无处安放，
> 于是要么现场加字段（违反"schema 已定稿"）、要么把开关做成不落盘（违反 D20）。本表把口径定死。

| 字段 | 类型 | 默认值 | 单位 / 取值域 | 与每文件夹字段的关系 | 来源 |
|---|---|---|---|---|---|
| `theme` | string | `"auto"` | `dark` \| `light` \| `auto` | **只认全局**（D7）；`folders[].appearance` 无此字段 | D7 |
| `glassStrength` | number | `0.5` | **0–1 归一化** | 只认全局（D7） | UI-v3 §5 滑块 |
| `expand` | string | `"down"` | `down` \| `right` | `folders[].appearance.expand` **可覆盖**（D1） | D1 |
| `grid` | string | `"3x3"` | `3x3` \| `4x4` \| `5x4` | **仅作新建文件夹的默认值**；既有文件夹读 `appearance.grid` | D2 |
| `collapseAfterLaunch` | bool | `false` | — | 只认全局（D20） | **D20** |
| `hotkey` | string | `"Ctrl+Alt+Space"` | 修饰键+键名 | 只认全局 | D15 |
| `coexistWarn` | bool | `true` | — | 只认全局；**F20 缓议 → B6 可写但不读取** | F20 |
| `portable` | bool | `false` | — | 决定数据根路径；**F13 缓议 → B6 可写但不读取** | D14 |
| `onboardingDone` | bool | `false` | — | 只认全局；**F10 缓议 → B6 可写但不读取** | F10 |
| `autostart` | bool | `false` | — | 只认全局；写 HKCU Run 需用户单独同意 | D4 |

**三条必须遵守的实现纪律**：

1. **`glassStrength` 的单位换算只发生在 UI 层**。schema 存 0–1；设置面板滑块是 0–100；
   `n = 1.20 + (v/100)×0.60`、`bezelWidth = round(8 + (v/100)×20)`（[UI-v3 §5](MacFolder-UI样式与交互-v3.md)）——
   换算代码只在设置面板的读写两侧各出现一次，**Renderer / ConfigStore 不得重复实现这套公式**。
2. **"写而不读"的三字段**（`coexistWarn` / `portable` / `onboardingDone`）必须在代码注释与证据里写明"随 F20/F13/F10 缓议预留"，
   **防止又一次"骨架即终态"的错觉**（FD-10 的教训：B1 只做共存进程记录，曾被误读成 F19/F20 已落地）。
3. **取值校验**：读取时对每个字段做白名单/区间校验，非法值回落默认并**在日志里记录原值**（与 §7.1"原子写"的健壮性要求一致）。

> **v3 schema 变更（`schema: 1 → 2`，单向迁移；来源 FD-01 / FD-06 / FD-13）**
>
> | 变更 | 原因 | 迁移规则 |
> |---|---|---|
> | 每文件夹 `monitor` + `x` + `y` → **`positions: { "<monitor-id>": {x,y} }` 映射** + `lastMonitor` | A12 要求"每个显示器独立记忆位置"，旧结构（单 `monitor` + 单 `x/y`）**无法表达两份坐标** | 旧的 `monitor/x/y` 升为 `positions[旧 monitor] = {x,y}`，并置 `lastMonitor = 旧 monitor`；旧字段删除 |
> | 每文件夹 `appearance.{theme}` **删除** → 全局 `settings.theme` | [decisions](decisions.md) **D7 = v1 不做每文件夹独立外观**（全局一套）；旧 schema 的每文件夹 `theme` 与 D7 直接矛盾 | 取**第一个**文件夹的 `appearance.theme` 写入 `settings.theme`（缺省 `auto`）；其余文件夹的同名字段丢弃并在迁移日志中记录 |
> | 每文件夹 `appearance.{grid, expand}` **保留** | D2（网格容量可配）与 D1（展开方向可配）**本来就是每文件夹语义**（每个文件夹容量不同是真实需求） | 不变 |
> | **新增全局 `settings` 对象** | 目标 5「重启后外观保持不变」此前**无落盘路径**（主题/强度改了没处存） | 新对象，缺省值见上；旧配置无此对象时按缺省填充 |
> | `schema` 版本号 `1 → 2` | 迁移表需要版本判据 | 见 §7.1"迁移" |
>
> **实现纪律**：迁移必须**先备份**（`folders.json.bak-v1`）再写；迁移函数是**单向**的（1→2），不做 2→1 降级（降级会丢多显示器坐标）。
> **v4 补充（KI-038）**：`1 → 2` 迁移**不新增 `schema` 版本号**（字段补齐属同一 schema 内的补全，不是结构变更）；
> 旧 v1 配置迁移到 v2 时，`settings` 按上表**逐字段填默认值**，`collapseAfterLaunch`/`grid`/`coexistWarn` 同样取默认值。

- **两种数据源模式**：
  - `owned`（默认）：程序自己管理一个数据目录（默认隐藏），条目由程序增删；
  - `mirror`（可选）：镜像一个**真实文件夹**（如 `桌面\游戏`），用户既能在面板里拖，也能在资源管理器里丢文件。
  - **数据根路径（D8 + D14，FD-13 的落点）**：默认 `%APPDATA%\MacFolder\`；`settings.portable = true` 时数据根改为 **exe 同目录**（便携模式）。两者共用同一份 schema，只有根路径不同（ConfigStore 需要一个"根路径解析"入口，B6 落盘）。
- **原子写**：写 `folders.json.tmp` → `FlushFileBuffers` → `ReplaceFile`；保留 `folders.json.bak`（上一个版本）。
- **迁移**：`schema` 版本号 + 单向升级函数表（当前表：`1 → 2`，见上方 v3 schema 变更）。
- **全局设置与每文件夹设置的关系（唯一口径）**：`settings` 是**全局默认**；`folders[].appearance` 只允许**覆盖 `grid` 与 `expand`**。渲染时按"每文件夹值 ?? 全局值"取值；**`theme` 与 `glassStrength` 只认全局**（D7）。

### 7.2 IconService

```
SHCreateItemFromParsingName(path) → IShellItemImageFactory::GetImage(
    {256,256}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK) → HBITMAP → WIC PNG → 缓存
```
- 缓存键：`sha1(路径 + mtime + size + 目标 .lnk 的 mtime)`；目录：`%APPDATA%\MacFolder\icons\`。
- UWP/Store 应用：`.lnk` 存在时按其目标取图标；无 `.lnk` 时用 `IApplicationActivationManager` 的场景另加白名单（v1 可只支持 `.lnk`）。
- 高 DPI：缓存 256px 单份，落屏时按 DPI 缩放；若 200% + 大图标出现模糊，再引入 128/256/512 多档。

### 7.3 ShortcutService

- `IShellLinkW` + `IPersistFile::Load` 读取：`GetPath(SLGP_RAWPATH)`、`GetArguments`、`GetWorkingDirectory`、`GetIconLocation`、`GetDescription`。
- 显示名优先级：用户自定义 > `.lnk` 的 `GetDescription` > 去掉 `- 快捷方式` 后缀的文件名。
- 目标失效检测：`GetFileAttributesW` 失败 → 标记 `missing`。
- **移除引用（v3 新增，FD-04/FD-14）**：`RemoveReference(folderId, itemPath)` —— 从 `items[]` 删除该条目并重排 `order`、原子落盘（§7.1）、发 `ShellChangeNotify` 让面板刷新。**只移除配置里的引用，不删除被指向的实体文件**（含拖入时复制进 `owned` 目录的那份 —— 见下方"与拖入的边界"）。该操作**计入撤销栈**（D17，`Ctrl+Z` 可还原），并与 A7 的"目标已丢失 → 是否移除？"闭环直连：A7 此前只做到"标记 + 提示"，**移除动作本身从未落实到模块与批次**，本节即为其落点（B5）。
  - **与拖入的边界（重要）**：`owned` 模式下拖入 `.lnk`/文档 = **复制进 `owned` 数据目录**（§3 拖入行，FD-03）。因此"移除引用"是否连带删除 `owned` 目录里的那份副本，**须与撤销语义一致**：本版定为**一并删除副本**（否则 `owned` 目录会积累孤儿文件），撤销时**同时恢复引用与副本**。`.exe` 条目不复制实体，移除仅删引用。
  - **与 D16 的边界**：条目菜单**不含"删除实体文件"**（D16）。"移除引用"删除的是**程序自己管理的 `owned` 副本**，不是用户的原始文件 —— 两者不冲突，但文案必须让用户看出区别（菜单项写"移除引用"，不写"删除"）。

### 7.4 LaunchService

- `ShellExecuteEx`，`SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_INVOKEIDLIST`；`.lnk` 直接执行以保留参数/工作目录/起始位置。
- 管理员运行（`Shift` 单击）：`ShellExecuteEx` + `runas` 动词（失败即放弃，不静默提权）。
- 失败处理：`Shell_NotifyIcon` 气泡 + 高亮该条目 3 秒 + 提供"打开所在文件夹"。

### 7.5 ShellObserver

- `owned` 模式：`ReadDirectoryChangesW`（本程序是唯一写入者，成本低、可靠）；
- `mirror` 模式：同上，并在自身写入后抑制回声（写操作打时间戳，300ms 内忽略同路径事件）。
- 去抖 300ms 合并批量变化，只重绘受影响格子。

### 7.6 FolderWidget（窗口）

- 样式：`WS_POPUP`，扩展样式 `WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`（展开时按需去掉 `NOACTIVATE` 以接收键盘）；**不用** `WS_EX_TRANSPARENT`。
- 透明与合成（两条路线，M1 用路线 1）：
  - **路线 1**：`WS_EX_LAYERED` + `UpdateLayeredWindow`（简单、全窗 α、CPU 合成，适合小面积）；
  - **路线 2（B7a 评估）**：**DirectComposition** + D2D swapchain（GPU 合成、更顺滑；工作量更大）。
- 命中测试：自绘命中表（每条目矩形 + 圆角图标区），不用子窗口（避免闪烁与 Z 序问题）。
- 面板外点击收起：展开时 `SetCapture` 或临时注册 `WM_ACTIVATE`/`WM_KILLFOCUS`，**不使用全局钩子**。

### 7.7 LayoutEngine

- 以 DIP 为单位计算，落屏乘 `GetDpiForWindow()`；
- 网格：`cols × rows`（3×3/4×4/5×4），间距 8 DIP，格子 92×92 DIP；
- 分页：`perPage = cols*rows`，底部圆点 6 DIP；**翻页交互见 §3 满员行**（滚轮 / 点圆点 / `PageUp`·`PageDown`、`←`·`→`），分页是**唯一形态**（FD-09）；
- 展开方向 `down`（默认，锚点左上不动）/ `right`；
- **边缘避让（v3 新增，FD-15）**：落位计算先按展开方向取候选矩形，再依次应用"四边 clamp → 任务栏（工作区）clamp → 与图标不重叠偏移 8 DIP"，**最后**才交给 Animator 做动画；**避让不得改变图标锚点**。完整规则见 §3"边缘避让 / clamp"行。

### 7.8 Animator

- 时间驱动：`QueryPerformanceCounter` 取 Δt，缓动 `1 - pow(1-t, 3)` 或 cubic-bezier 近似；
- 帧对齐：`DwmFlush()`；
- 属性：位置、尺寸、透明度、缩放、悬停高亮；
- 动画结束后停止计时器（`SetTimer` 只在动画期间存在）。

### 7.9 DropTarget

- 拖入：实现 `IDropTarget`，`RegisterDragDrop(hwnd, this)`；格式 `CF_HDROP`（+ `CF_UNICODETEXT` 作为 URL 快捷方式兜底）。
- 判定：`.lnk/.exe/.url/文档` 直接加入；**文件夹**询问"加入为子文件夹（v2）还是忽略"；对 `.exe` 默认创建指向它的条目（不复制实体，避免大文件搬运）。
- **源文件处置（v3 定案，FD-03）—— 此前从未定义，且与 §1.2 非目标潜在冲突**：
  | 拖入对象 | 处置 | 理由 |
  |---|---|---|
  | `.lnk` / `.url` / 文档 | **复制进 `owned` 数据目录**（`.macfolder\<id>\`），并在 `items[]` 建条目 | 与 §1.2"不动用户现有桌面图标"一致：桌面原件**保留**，用户不会"拖一下桌面图标就消失" |
  | `.exe` | **创建指向它的条目，不复制实体** | 避免几十 MB ~ 数 GB 的文件搬运（沿用 v2 口径） |
  | 文件夹 | 询问"加入为子文件夹（v2 功能）还是忽略"；选忽略则**什么都不做** | 沿用 v2；本版不新增语义 |
  - **不提供"移动"选项**（不给用户"移动源文件"的选择，避免两条语义并存）；桌面清理需求由 F11"从桌面一键导入"承担（语义同样是**复制，不是移动**，见 [功能增量建议-v2](MacFolder-功能增量建议-v2.md) F11）。
  - **落盘时序**：先复制 → 再写 `items[]` → 再原子落盘；**A2 的 ≤300ms 从"拖放释放"计到"落盘完成 + 面板出现"**，大文件复制可能超时 —— 因此**面板先出现占位条目（≤300ms），复制在 Worker 线程完成后替换**（A2 验收补充项）。
- 拖出：`IDataObject` + `DoDragDrop`，提供 `CF_HDROP`（`Preferred DropEffect` 决定复制/移动）。**`owned` 模式下拖出即移动 `owned` 副本**（用户视角是"把快捷方式拿到桌面上"），该移动**计入撤销栈**（D17）。
- 内部排序：不启动 OLE 拖放，直接用鼠标捕获 + 落点动画（更跟手）。
- **多选与批量（v3 新增，FD-02/F4）**：多选状态下拖出/移除按**批量**执行，一次性落盘（不做 N 次单条写）；跨页拖动由 LayoutEngine 提供"目标页"落点（F5）。**仅在 F4 采纳后启用**；修饰键口径见 §3"修饰键矩阵"。

#### 7.9.1 拖出与撤销的边界语义（v4 新增 · KI-040 的唯一口径）

> **为什么补**：v3 定了"拖出 = 移动 owned 副本、计入撤销栈（D17）""移除引用 = 连带删副本、撤销时一并恢复（§7.3）"，
> 但**三条边界没定义**，B5 实现时只能现场发明：
> ① 拖到**非资源管理器**目标（QQ 聊天窗 / 回收站 / 压缩软件）时 `Preferred DropEffect` 由目标决定，可能是 `DROP_LINK`（只建链接、源不动）—— 栈里该记哪种？
> ② 拖出后用户**又删了那个文件**再按 Ctrl+Z，"还原正确"是什么？
> ③ 若真是"移动"，`owned` 副本被搬走而条目仍保留 → 条目立刻变成 A7 灰显（"目标已丢失"），与"拖出"的直观预期（拿到一份、面板里还在）相反。
>
> **本节把三条一次定死。**

**1）拖出的 effect 三分与栈内记录**

| 拖出目标 | 实际 effect | 栈内记录 | 说明 |
|---|---|---|---|
| 桌面 / 资源管理器 | `DROP_COPY` 或 `DROP_MOVE`（由目标与用户按键决定） | `effect: copy\|move` + `destPath` | 常规路径 |
| 只接受链接的目标（聊天窗等） | `DROP_LINK` | `effect: link` + `destPath` | 仅建 `.lnk`，**owned 副本不动** |
| 回收站 | `DROP_MOVE` | `effect: move` + `destPath` | 回收站是移动语义；撤销 = 从回收站还原 |

> **实现要求**：`DoDragDrop` 返回后必须读回**目标实际采用的 effect**（`IDataObject` 的 `GetData`/`DROPEFFECT` 回写），
> **不得假定**"我们给了 `CF_HDROP` 就是复制"。栈条目记为 `{ op:'dragOut', itemPath, ownedCopyPath?, destPath, effect }`。

**2）还原前的目标存在性检查（必须先查再还原）**

- 撤销「拖出」时，**先检查 `destPath` 是否仍存在**：
  - **存在** → 按 `effect` 反做（`move` 把副本搬回 `owned`；`copy`/`link` 删掉 destPath 那一份）；
  - **不存在**（用户已删）→ **只还原面板引用**，并 toast 明说「原目标已不在，已恢复面板引用」。
- **判据**：A14 的"还原且落盘正确"在上述两种情况下都算正确，**但必须在证据里分别给出用例**（B5 `--test-undo` 至少覆盖：正常还原 / 目标已删还原 / 连续 ≥3 次还原）。

**3）"拖出"后条目与副本的口径（v4 定案：复制，不是移动）**

- **`owned` 副本在拖出后保留**，条目也保留。用户视角 = "从面板里拿一份到桌面上"，桌面/资源管理器里多出一个副本，面板内容不变。
- **只有"移除引用"（§7.3）才删除 `owned` 副本**，且计入撤销栈、撤销时同时恢复引用与副本。
- **由此消掉的矛盾**：若按 v3 字面"拖出即移动 owned 副本"，副本被搬走而条目保留 → 条目立即变 A7 灰显；
  本版把拖出统一为**复制语义**，`.lnk` 拖出到资源管理器时按目标要求可为移动，但**那种情况下条目同步移除**（与"移动"自洽），并计入撤销栈。
- **文案约束**：菜单与提示不得出现"移动源文件"字样（§3 拖入行已定"不提供移动选项"）；拖出 toast 说「已复制到 <目标>」。

### 7.10 TrayHost / 单实例 / 自启

- 托盘：`Shell_NotifyIconW` + `WM_APP+1` 回调；菜单项：**显示全部 / 隐藏全部 / 新建文件夹 / 设置 / 关于 / 退出**（**6 项**；v3 补齐"关于"，FD-20 —— 此前本行只有 5 项，与 [decisions](decisions.md) D6 的 6 项推荐不一致）。  - **"关于"对话框**内容：产品名 + 版本号 + 许可证（MIT 全文入口）+ 第三方依赖声明（`third_party/liquid-glass` 仅用于设计样板，产品端零依赖）。**权利主体沿用 `MacFolder <macfolder@local>`**（[known-issues](known-issues.md) KI-022 已按用户 2026-10-11 决定保持现状）。
- 单实例：`CreateMutexW(L"Global\\MacFolder.SingleInstance")` + 命名管道把"打开设置"等指令转给首实例。
- 自启：`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`，**默认关闭**，由用户显式打开（D4）。
- **全局热键（v3 新增，F1/D15）**：`RegisterHotKey`（**不是钩子**，不违反附录 C —— 附录 C 禁止的是 `WH_MOUSE_LL`/`WH_KEYBOARD_LL` 一类低级钩子）。默认键位 `Ctrl+Alt+Space`，注册失败（被占用）时**提示冲突并引导改键**，不静默失败。

---

## 8. 构建与工程布局（零新装，全部实测可用）

| 组件 | 实测路径/版本 |
|---|---|
| 编译器 | `C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231\bin\Hostx64\x64\cl.exe`（`cl` 报 19.51.36257） |
| 环境脚本 | `...\VC\Auxiliary\Build\vcvars64.bat` ✅ |
| CMake | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe` → **4.3.1-msvc1** ✅ |
| Ninja | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe` ✅ |
| MSBuild | `...\MSBuild\Current\Bin\MSBuild.exe`（18.10.1）✅ |
| Windows SDK | `C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0`（`d2d1_3.h` / `dwrite_3.h` / `wincodec.h` / `shobjidl_core.h` / `dwmapi.h` / `shellscalingapi.h` 均在）✅ |
| .NET SDK | **无**（`dotnet --list-sdks` = 0）→ 与本方案无关 |
| Rust / cargo | **无** → 不使用 Tauri 路线 |

```
macfolder/
├─ CMakeLists.txt                 # /W4 /permissive- /std:c++20, UNICODE
├─ src/
│  ├─ main.cpp
│  ├─ app/        App, SingleInstance, CommandLine, Tray
│  ├─ config/     ConfigStore, AtomicFile
│  ├─ shell/      IconService, ShortcutService, LaunchService, ShellObserver
│  ├─ ui/         FolderWindow, Renderer, LayoutEngine, Animator, InputRouter, DropTarget, Theme
│  └─ common/     Dpi, Log, Strings, Json（自研最小读写器）
├─ assets/        icon.ico, strings.zh-CN.json, strings.en.json
├─ tools/         env-check.ps1 · regression.ps1 · prove-gate-can-fail.ps1 · prove-env-check-can-fail.ps1（已落地）；
│                 bench.ps1 由 B4 产出；探针以 `--probe-*` 开关内置在 exe 内，不单独建目录
└─ docs/          设计 · UI 规格 · 批次计划 · decisions · known-issues · evidence/
```

**构建命令（示例）**

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

依赖策略：**零第三方依赖**（JSON 用自研最小读写器），避免引入包管理器与网络依赖。样板用的 `third_party/liquid-glass/` 只服务 `design/`，**产品端不引用**。

---

## 9. 里程碑（每步含产物与验证）

| 里程碑 | 对应批次 | 内容 | 产物 | 验证 |
|---|---|---|---|---|
| **M1** | B1 | 桌面层骨架：**四支探针** + 钉底窗口 + 托盘 + 单实例 | `B1-*.log`（四份）+ 截图 | §6.2 的 6 项实验全过 + 抓帧 / 效果链可行性结论 |
| **M2** | B2′ | 图标与启动：IconService / ShortcutService / LaunchService | `--probe-icons` 导出 20 个 PNG；`--test-launch` 100 次 | A1、A7、A8 |
| **M3** | B4 / B5 / B6 | 展开、网格、拖放、排序、持久化 | 面板可用，配置落盘 | A2、A3、A5、A6、A11、A12（＋F 采纳后的 A13–A19、A21、A23） |
| **M4** | B7a / B7b | Mac 观感：**材质链**（抓帧 + D2D 效果链；保底自绘必做）、阴影、弹簧动画、分页圆点、浅/深色 | 材质对照截图 + 截图矩阵 | A3、A4、A6、A8（＋A20、A22） |
| **M5** | B8 | 收尾：多文件夹管理、自启开关、崩溃恢复、打包 | 单文件 exe（可选安装器） | A9、A10 与全部验收（A1–A23） |

---

## 10. 风险与对策

| 风险 | 影响 | 对策 |
|---|---|---|
| Win11 25H2 桌面层结构变化，L1 挂载失败 | 观感达不到"像原生图标" | 已设计 L2/L3 回退；M1 先实验再决定；**F19 运行时降级开关**（F 采纳后）让用户可自行切换 |
| 与现有桌面工具冲突（Winstep Nexus、DeskBox 残留、MuMu、Lossless Scaling） | Z 序争夺、闪烁 | 检测同类进程并提示；不注册全局钩子；只动自己的窗口 |
| 无签名 exe 被杀软/SmartScreen 拦截 | 无法运行/发布 | 本机自用不发布；如需发布则代码签名（另议） |
| 分层窗口 + 大面板的 CPU 合成开销 | 展开时掉帧 | M4 评估切 DirectComposition；限制面板面积；静止不重绘 |
| 拖放与 UAC/管理员进程交互 | 拖放被 UIPI 阻断 | 拖放只依赖资源管理器一侧（同权限），不跨完整性级别 |
| 你机器上残留的 DeskBox 自启项（指向已失效路径） | 无关但干扰排查 | 记录在案，**是否清理由你决定** |
| `--probe` 类实验影响你的桌面 | 打扰使用 | 探针默认在右下角小尺寸运行、5 秒后自退、写入日志后结束 |
| **全局热键被其他程序占用**（v3 新增，F1/D15） | `RegisterHotKey` 返回失败，热键形同虚设 | 提示冲突并允许改键（默认 `Ctrl+Alt+Space`）；**不静默失败**（§7.10） |
| **便携模式与"A10 无残留"口径冲突**（v3 新增，F13/D14） | 数据写在 exe 同目录，可能与 A10 的"无残留"判定相撞 | A10/A19 已明确口径：**无「系统」残留（HKCU / %APPDATA% / 托盘）**，程序目录是数据本体（A19） |
| **`owned` 目录孤儿文件**（v3 新增，FD-04） | 拖入复制 + 移除引用只删配置 → 副本越积越多 | §7.3 定为"移除引用**连带删除 `owned` 副本**，撤销时一并恢复" |

---

## 11. 待你确认的开放问题

> **本节已并入 [decisions.md](decisions.md)，且已于 2026-10-11 闭合（D1–D20 全部有结论，按推荐默认）**。
> 以下 8 项对应 **D1–D8**；另新增 **D9–D13**（圆角/时长取代、B7 拆分、`--probe-duplication` 进 B1、证据命名、材质口径）、**D14–D19**（功能增量带来的新决策）、**D20**（启动后收起默认值，FD-08 抽出）。
> **结论见 decisions.md 的"状态"列；本节仅保留原提问，作为"这批决策当初在问什么"的记录。**

1. 展开方向默认**向下**？（可选向右）→ **D1 = 向下，空间不足自动翻转**
2. 网格容量默认 **3×3** 还是 4×4？→ **D2 = 3×3（可配 4×4/5×4）**
3. 要不要**镜像真实文件夹**模式（能把桌面上的 `游戏` 文件夹直接变成一个程序文件夹）？→ **D3 = v1 不做**
4. 要不要**开机自启**（默认关）？→ **D4 = 默认关，开启需单独同意**
5. 界面图标下是否显示名称（Mac 显示名称；纯图标更简洁）？→ **D5 = 显示，2 行 + 末尾截断 + tooltip**
6. 托盘 + 设置窗口需要多复杂（仅开关项 vs 完整设置面板）？→ **D6 = 中等三组 + 折射强度滑块；托盘 6 项**
7. 是否需要**多套外观**（每个文件夹不同主题/容量）？→ **D7 = v1 不做每文件夹独立外观（仅 grid/expand 可覆盖，见 §7.1）**
8. 数据目录默认放在 `%APPDATA%\MacFolder\folders\`（隐藏、不占桌面），还是 `桌面\.macfolder\`（可见、方便直接丢文件）？→ **D8 = `%APPDATA%\MacFolder\`；D14 = 便携为可选开关**

---

## 附录 A · 开源项目调研结果（2026-10-11 实测）

| 项目 | ★ | 许可证 | 技术栈 | 匹配度 | 结论 |
|---|---|---|---|---|---|
| `DeskRipple/deskripple` | 13 | **无源码（仅二进制）** | 未公开 | ★★★★★ 桌面图标沉于窗口之下 + 悬停/点击展开网格 + 5 种展开样式 | 只能当**行为标杆**，不可复用 |
| `ivintr/ShortcutGrouper` | 0 | **MIT** | C++ / Direct2D / COM 外壳扩展 / CMake / MSIX | ★★★★★ 桌面文件夹挂件、拖入加入、点击展开、托盘、亚克力 | **唯一可合法 fork 的近似实现**（本方案未采用，但可作参考实现阅读） |
| `Tianyu199509/DeskBox` | 6653 | GPL-3.0 | C# / WinUI 3 | ★★★ 成熟桌面整理器（本机留有配置与失效自启项） | GPL 传染 + 作者暂不收外部 PR；**只读其架构文档借鉴思路** |
| `Yuch3nE/luciddesk` | 11 | MIT | Rust | ★★★ 桌面/文件夹面板 + Everything + Agent CLI | 本机无 Rust 工具链 |
| `jensroth-git/WinLaunch` | 291 | MIT | C# | ★★ 全屏 Launchpad（非桌面文件夹） | 停更（2024-06） |
| `cairoshell/cairoshell` | 3386 | Apache-2.0 | C# | ★★ 整套桌面环境 | 定位不同、工程量过大 |
| `CrankZ/qi-launch` | 18 | **无许可证** | Rust + Tauri | ★★★ Win/macOS 启动台 | **禁止复用** |
| `YusufEren97/FoldRa` | 7 | **无许可证**（README 挂 MIT 徽章但无 LICENSE 文件） | C# / .NET Framework 4.8 | ★★★★ 桌面文件夹挂件 | **禁止复用**；2025-12 停更 |
| `SrQubit-dev/TapTiles` | 1 | GPL-3.0 | Python | ★ | 无发布版，排除 |

> 合规红线：**只借鉴"思路/行为"**（不受版权保护），**不复制任何代码**；MIT 项目若要复用必须保留版权与许可声明。

## 附录 B · 先例阅读清单（只看思路）

- DeskBox 架构文档：`docs/architecture/[重要勿删]widget_zorder_lifecycle.md`、`[重要勿删]file_drag_stack_contract.md`、`drop_on_shortcut_open.md`、`file-drag-explorer-move-reclaim-20260929.md`（GPL 项目，**仅读不复用代码**）
- ShortcutGrouper：`README.md`（交互与安装形态）、`CMakeLists.txt`（工程组织）、`src/`（Direct2D 渲染与外壳扩展做法）
- Microsoft 官方文档：`IShellItemImageFactory`、`IShellLinkW`、`IDropTarget`/`IDataObject`、Direct2D/DirectWrite、DirectComposition、DWM backdrop、`SetProcessDpiAwarenessContext`、`SHQueryUserNotificationState`

## 附录 C · 禁止事项（编码阶段的硬约束）

1. 不注入真实鼠标/键盘输入到桌面或他人窗口（不用 `SendInput`/`mouse_event`/`SetCursorPos`；不使用全局钩子）；
2. 不 `SetWindowPos` 他人窗口、不 hook 其他进程；
3. 不在未获同意时写自启动项 / 改系统设置 / 装驱动；
4. 不复制 GPL / 无许可证项目的任何代码；
5. 不在用户桌面上运行会打扰使用的前台实验（探针须小尺寸、自动退出、有日志）。

## 附录 C.2 · 产品端 C++ 编码红线（v4 新增 · KI-037）

> **来源**：[代码审查-性能与安全-v1.md](代码审查-性能与安全-v1.md) §4（2026-10-11 产出，**此前未登记、未排期**）。
> **为什么并入设计**：B1 即将开始写产品代码，而红线若留在一份未排期的审查报告里，等于"无红线文档地"动工。
> 这 8 条与附录 C 同级，**代码评审时逐条对照**；违反任一条 = 该批不得过门禁第 2 条。

| # | 红线 | 具体要求 |
|---|---|---|
| 1 | **抓帧的隐私边界（最高敏感）** | `IDXGIOutputDuplication` 会拿到**全屏像素（含他人窗口内容）**。必须：① 只按挂件/面板包围盒做区域拷贝；② 用完立即 `ReleaseFrame`；③ **绝不落盘、绝不外发**；④ 限定抓帧频率（≤30fps，且静止时停抓）；⑤ 崩溃转储若开启，须提示用户并按需脱敏（转储可能含抓帧内容/路径） |
| 2 | **启动路径注入** | 解析并启动 `.lnk` 时，用 `CreateProcess`/`ShellExecuteEx` **直接传 argv**；**禁止**拼接字符串走 `cmd /c`；路径按 `CommandLineToArgvW` 语义反推校验 |
| 3 | **`.lnk`/图标是不可信输入** | 目标指向 UNC/网络路径（`\\host\share`）可能触发 NTLM 外泄 —— 展示前标记、**默认不自动解析网络目标**；`IShellLink` 解析失败需降级不崩 |
| 4 | **WIC 解码放大攻击** | 解任意 `.ico/.png/.jpg` 前**先读尺寸、设上限**（如 ≤4096²），防解码炸弹；每步检查 `HRESULT` |
| 5 | **配置文件写入** | `ConfigStore` 原子写（临时文件 + `ReplaceFile`）；**文件名不得直接取自文件夹名**（`..`/保留名/超长/非法字符需白名单化），防路径穿越 |
| 6 | **Z 序与窗口** | 坚守附录 C —— 不 `SetWindowPos` 他人窗口、不装全局钩子/`SendInput`；桌面层三级方案落地时，任何"降级开关"都**不得演变为对他人窗口的注入**（见 F19 的边界） |
| 7 | **自启动** | 写注册表/HKCU Run 必须**显式同意**（D4）；写入失败不影响主流程 |
| 8 | **资源生命周期** | COM 对象（`IShellItemImageFactory`/`IShellLinkW`/`IDXGIOutputDuplication`）与 D2D 资源必须有明确的释放点；线程池任务按 [设计 §5.1](#51-线程模型) 的 COM 单元规则初始化；`WDA_EXCLUDEFROMCAPTURE` 类窗口属性在窗口销毁前撤除 |

> **与门禁的关系**：B1 起每批的"验收通过"（门禁第 2 条）需附一句"本批代码已对照附录 C.2 逐条自查"，
> 触及第 1 条的批次（B7a-1/B7a-2）必须**单独在证据里写清隐私边界的实现方式**。

## 附录 D · 术语

| 术语 | 含义 |
|---|---|
| 程序文件夹 | 本项目的核心对象：桌面上的图标 + 展开后的快捷方式网格 |
| 微预览 | 收起态图标内部显示的 3×3 小图标 |
| 数据源模式 | `owned`（程序自管目录）/ `mirror`（镜像真实文件夹） |
| L1/L2/L3 | 桌面层 Z 序的三级实现方案（见 §6.1） |
