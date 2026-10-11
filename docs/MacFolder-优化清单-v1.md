# MacFolder 优化清单 · v1

| 项 | 值 |
|---|---|
| 版本 | v1 |
| 日期 | 2026-10-11 |
| 用途 | **一处看全**：已完成哪些优化、还剩哪些、每项归谁做、怎么算完成、涉及哪些文件 |
| 状态 | 已完成 **27 项**（R0 15 + R 轮 12）· 待办 **9 项**（B 批）· 待你拍板 **13 项**（D9 已采纳待追认） |
| 配套 | [批次计划-v2](MacFolder-工作流程与批次计划-v2.md)（流程与批次） · [known-issues](known-issues.md)（缺陷编号 KI-xxx） · [decisions](decisions.md)（D1–D13） · [设计-v2](Windows桌面程序文件夹-设计-v2.md) · `docs/evidence/`（证据） |
| 勾选规则 | 完成即改 `[x]`，并在同一次改动里更新 `known-issues.md` 状态与证据文件；**未完成/取消的项保留 `[ ]` 并写明原因，不许从清单里删掉** |

---

## 1. 已完成的优化（15 项，R0 轮）

### 1.1 流程优化（把"按一切顺利写的流程"改成"按踩过的坑写的流程"）

- [x] **批次计划升 v2**，24 条变更：必修 10（A10 映射写错、B7 预算矛盾、证据命名三套、引用 3 个不存在物、仍在问 git init、`--probe-duplication` 无处安放、A1 验证方式被自家硬约束禁止、"可机器验证"过强、A3 口径不一致、A1–A10 覆盖缺口）+ 该补 7 + 轻量化 7
- [x] **门禁 0（夹具可被反证）**：控制组必须报绿、实验组必须报红，两者都成立才算 PROOF PASS
- [x] **五条门禁**（构建 / 验收 / 证据可复现 / **文档-记忆同步** / 用户确认）替代原 4 条
- [x] **证据规范**：唯一命名 `<BATCH>-<slug>-<yyyyMMdd-HHmm>.<ext>` + 可复现三件套（命令 / 环境 / 允许差异区域）+ 单文件模板（取消独立批次报告）
- [x] **缺陷回流轮 R0–R4** + 批次状态词表（计划中 / 进行中 / 门禁通过 / 带缺陷收尾 / 熔断 / 中止）
- [x] **批次第 0 步 · 基线回归**（每批开工先跑 `tools/regression.ps1`）
- [x] **轻量化**：B2+B3 合并为 B2′；参与点 8 次 → **4 次**；风险表新增"工具链/夹具失真"一类；回退点改为"具体 tag + 可运行 exe"

### 1.2 工具与证据落地（3 支脚本，全部实测）

- [x] `tools/env-check.ps1` —— 11 项环境自检，**实测 11/11 通过、exit 0**（pwsh 7.6.6 · ACP=936 · Edge v156 · MSVC 14.51.36231 · CMake 4.3.1-msvc1 · SDK 头 4/4 · 第三方哈希 3/3）
- [x] `tools/regression.ps1` —— 基线回归，**实测全绿、exit 0（9.3s）**；v1 探针引用已随 v1 删除（P3-1）
- [x] `tools/prove-gate-can-fail.ps1` —— 门禁 0 夹具，**实测 PROOF FAIL、exit 2**，**独立复现 KI-002**（控制组 exit 0 且"自检全部通过"；实验组输出 `FAIL 点击回归整体未通过` 却仍 exit 0）
- [x] 证据归档 3 份：[ENV-check](evidence/ENV-check-20261011-1714.log) · [R0-regression](evidence/R0-regression-20261011-1714.log) · [R0-gate-proof](evidence/R0-gate-proof-20261011-1714.log)
- [x] `docs/known-issues.md` 建立（KI-001…KI-020，逐条指派 R1–R4）
- [x] `docs/decisions.md` 建立（D1–D13，含推荐默认、备选代价、影响批次）

### 1.3 旧版清理与设计升级

- [x] 删除被取代的 v1：批次计划-v1、UI 规格-v1、样板 v1 HTML + 8 张 PNG、v1 专用 `render.ps1`
- [x] **设计升 v2**：以"v1 全文（字节相同）+ **18 处更正**"生成，再删 v1 —— 保留架构 / 桌面层三级阶梯 / 模块设计 / 12 条验收 / 合规红线，并改正：
      A1 验证方式 → 程序内 API（不注入输入） · A3 → ≥95% 帧 ≤16.7ms 且 P99 ≤20ms · 新增 A11/A12 · 圆角 24/30 · 展开 300ms · 悬停 90ms · 删除 DWM backdrop · 四支探针进 B1 · §8 零依赖口径 · §11 指向 decisions
- [x] 引用与状态对齐 25 处（README / UI-v2 / 批次计划-v2 / 备忘 / known-issues / decisions）；**相对链接 67 条、失效 0 条**
- [x] 跨会话记忆更正（KI-007）：日志顶部追加"文档清理与流程优化（R0）"，写明 SRI 已撤销、`render.ps1` 已删除、v1 三件套已删除
- [x] 随清理关闭的缺陷：**KI-006 / 007 / 008 / 010 / 011 / 016 已关闭**，KI-013 收敛（只剩 v2 侧）
- [x] 提交并打 tag：`57d0be8` / **`v0.1.1-r0-plan-v2`**（旧版回溯：`git show v0.1-design-baseline:<path>`）

---

## 2. R 轮整改（12 项，已完成）

### R1 · P0 止损（先修，修完门禁才可信）

- [x] **KI-001**（P0）收起路径抛异常 + 留 **324×440 透明吃点击矩形** + 拖拽插入线失效 → 清空 `#grid` 后挂回 `#dropline`（或只删 `.cell`）+ 两个 helper 加空值兜底 + `applyLayout();renderLegend();` 提到 `hideDropLine()` 之前
- [x] **KI-002**（P0）门禁可打印 `FAIL` 却 exit 0 → `selftest-v2.ps1:104` 补 `$bad++` + 断言 `steps.Count -ge 3`
- [x] **R1 判据**：`tools/prove-gate-can-fail.ps1` 输出 **PROOF PASS**（此刻为 PROOF FAIL），且 `tools/regression.ps1` 全绿

### R2 · 门禁可信化

- [x] **KI-004** 尺寸 / 网格断言缺失：`$j.size`、`$j.gridCols`、收起态尺寸做等式断言（期望值取 `panelW()/panelH()` 公式与规格表）
- [x] **KI-005** 用例 7 → **13 个 URL**（补 04 规格标注 / 06 窗口覆盖 / 07 目标丢失 / 08 向右展开 / 09 设置面板 / 10 玻璃控件）+ 数字陈述改为"13 用例 + 1 组点击回归"
- [x] **KI-012** 脚本健壮性 6 项：解析失败不得沿用上一条数据、`errors` 缺键即失败、空用例表即失败、`01` 换真断言、临时文件唯一名 + `try/finally`、Edge stderr 单独落盘
- [x] **KI-013** 渲染确定性：样板加 `?clock=HH:mm` 固定时钟，并把"逐像素一致"改为"除右下 24×9 px 时钟区外一致"
- [x] **R2 判据**：**三种故意破坏**（改期望尺寸 / 改期望主题 / 坏 `clickTest`）都能让门禁变红

### R3 · 样板行为修复

- [x] **KI-003** HUD / 控件条 / 材质页纳入"内部点击"集合或各按钮 `stopPropagation` → 恢复展开/收起与网格/主题切换的净效果
- [x] **KI-014**（13 条）过渡动画从未运行 · `?grid=` 原型链绕过 · `missing` 全局状态按单条目渲染 · 设置面板读数与 `PRESETS` 不符且滑块不改参数 · z 序重叠 295×130 · `data-grid` 不同步 · "中间截断"标注与 `line-clamp` 不符 · `--t-page` 死 token · 拖放与 `#btnAdd` 只改提示不改数据 · `reapplyAllGlass` 可见性判据 · 键盘守卫 `closest` 兜底 · 自证串更新
- [x] **KI-018** 重复/冗余代码顺带清理（`applyLayout();renderTile();renderGrid();` 连续 3 次、`.mini` 重复声明）
- [x] **R3 判据**：13 用例 + 点击回归全绿；HUD 点"展开/收起"净效果非零；`?grid=constructor` 不再毁面板；过渡在 `--screenshot` 下实测存在（`--dump-dom` 结论须交叉验证）

### R4 · 契约与文档剩余项

- [x] **KI-009** `.gitattributes` 增 `third_party/** text eol=lf`，并在**全新克隆 + 工作区**两侧核对三份哈希与 PROVENANCE §2 相符
- [x] **KI-015** README 许可证口径与目录树、`.gitignore`（补 `*.dll`、删冗余行）、`LICENSE` 权利主体、PROVENANCE 补上游路径与 CSS 实际位置
- [x] **KI-020**（可选）在审查报告 v1 文件头补"三条更正"标注
- [x] **R 轮收尾**：证据归档 + 打 tag **`v0.2-design-baseline`**

> **有意延后**：KI-017 无障碍（`tabindex`/`role`/`aria`）—— 样板端不修，改在**产品端 B4/B7b** 验收；KI-019 DeskBox 残留自启项 —— 等你决定是否清理。

---

### v3 复审修复（10 项，2026-10-11 晚，全部 [x]）

- [x] **P2-1** `.gitignore` 补 `*.dll`（与 `*.obj/*.pdb/*.lib/*.exe` 同组）→ `git check-ignore` 生效
- [x] **P2-2** `LICENSE` 权利主体保持 `MacFolder <macfolder@local>`（上轮口径）；**仍需用户最终拍板真实主体**（见 known-issues KI-022）
- [x] **P2-3** `selftest-v2.ps1` 换行规范化（消除 144 个孤立 CR）→ `git ls-files --eol` 显示 `i/crlf w/crlf`
- [x] **P2-4** 头部统计更新：已完成 27（R0 15 + R 轮 12）· 待办 9（B 批）· 待拍板 13（D9 已采纳待追认）
- [x] **P2-5** `selftest-v2.ps1` 补 `?grid=constructor` 负向用例（14 用例）→ 恶意 grid 参数下用例能报红（破坏实验见证据）
- [x] **P2-6** `selftest-v2.ps1` 补 missing 全局样式（`missingCells==nCells`）与滑块读数（`iorTxt` 与 `PRESETS.soft` 相符）断言
- [x] **P3-1** `tools/regression.ps1` 移除 v1 探针引用（`probe-v1-click.ps1` 已随 v1 删除）
- [x] **P3-2** 证据文件重命名符合 D12：`R2-break-proof-20261011-1920.log`（原缺 `HHmm`）
- [x] **P3-3** `README` 待确认段反映 D9 已采纳（圆角 24/30、展开 300ms、悬停 90ms）
- [x] **P3-4** 动画无断言（观察项）：`selftest-v2.ps1` 头部注明"过渡动画需 `--screenshot` 下人工/截图核验"

---

## 3. 待办 · B 批施工（9 项）

- [ ] **B0 设计定稿**：D1–D13 全部有结论（不允许"待定"进 B1）→ `decisions.md` 定稿；必要时产出设计文档增量
- [ ] **B1 骨架 + 四支探针**（4–7h）：CMake C++20 `/W4` UNICODE · 日志 · 命令行 · `--probe-desktop-layer` · `--probe-duplication` · `--probe-dwm-backdrop` · `--probe-glass-chain` · 钉底窗口 + 位置最小配置 · 托盘 + 单实例 → **拍板 L1/L2/L3 与材质路线**
- [ ] **B2′ 外壳服务**（5–7h）：IconService · ShortcutService · LaunchService · `--probe-icons`（20 个异构条目 20/20）· `--test-launch`（100/100）→ A1、A7、A8
- [ ] **B4 窗口/网格/展开收起**（4–6h）：帧时 ≥95% 帧 ≤16.7ms 且 P99 ≤20ms · 静止零重绘 · 3×3/4×4/5×4 + 空态 · DPI 125/150/200% · 多屏位置记忆 → A3 初测、A6、A12；**产出 `tools/bench.ps1`**
- [ ] **B5 拖放与排序**（4–6h）：`IDropTarget` · `IDataObject`/`DoDragDrop` 拖出 · 内部排序 · 落盘顺序 → A2、A11（50 次零丢失，拖入 ≤300ms）
- [ ] **B6 持久化与多文件夹**（3–5h）：ConfigStore 原子写 + `.bak` + 迁移 · 多实例 · 托盘菜单 · IPC · 自启开关（默认关，**需单独同意**）→ A5、A4 初测
- [ ] **B7a 材质链**（8–14h）：抓帧 + D2D 效果链（目标）／自绘 α 混合 + 亮边 + 镜面高光（**保底必做**）→ 单帧耗时进 60fps 预算、自反馈验证
- [ ] **B7b 细节与主题**（4–8h）：阴影 · 弹簧动画 · 分页圆点 · 浅深/跟随系统 · 截断 + tooltip → A3、A4、A6、A8 复测 + 观感拍板
- [ ] **B8 收尾与全量验收**（3–5h）：崩溃恢复 · 打包 · 卸载清理 · **A1–A12 全量**（打包版必须重跑）→ 你签字

**总量估算**：R 轮 8–13h + B 批 35–56h ≈ **43–69h**（不含试用与返工）。

---

## 4. 待你拍板（13 项，均在 [decisions.md](decisions.md)）

- [ ] **D1** 展开方向（推荐：向下，空间不足自动翻转）
- [ ] **D2** 网格容量（推荐：3×3，可配 4×4/5×4）
- [ ] **D3** 镜像真实文件夹（推荐：v1 不做）
- [ ] **D4** 开机自启（推荐：默认关，开启需单独确认）
- [ ] **D5** 是否显示名称（推荐：显示，2 行 + tooltip；截断策略待定）
- [ ] **D6** 设置面板复杂度（推荐：中等三组 + 折射强度滑块）
- [ ] **D7** 每文件夹独立外观（推荐：v1 不做）
- [ ] **D8** 数据目录（推荐：`%APPDATA%\MacFolder\folders\`）
- [ ] **D9** 圆角/时长取代（**设计-v2 已采纳，待你追认**）
- [ ] **D10** B7 拆 B7a/B7b 与预算重估（推荐：拆）
- [ ] **D11** `--probe-duplication` 等三支探针进 B1（推荐：进）
- [ ] **D12** 证据唯一命名 + 取消独立批次报告（推荐：采纳）
- [ ] **D13** 材质口径：保底必做 / 真折射为目标（推荐：采纳）
- [x] **P1–P3 流程项**已采纳：B2+B3 合并为 B2′ · 参与点压到 4 次 · 只在 B0 / B1 / B4+B5 / B7b / B8 停等

> **2026-10-11 追加 · 功能增量（v3）**：[功能增量建议-v1](MacFolder-功能增量建议-v1.md) 的 **F1–F20** 与由此新增的 **D14–D19** 一并待你拍板；
> 批次落点已并入 [批次计划-v3](MacFolder-工作流程与批次计划-v3.md) §0.0，验收新增 A13–A20（仅对应 F 采纳后生效）。总量重估 **43–69h → 54–84h**。

---

## 5. 本次优化涉及的文件清单

### 5.1 新增（10）

| 文件 | 作用 |
|---|---|
| [docs/MacFolder-工作流程与批次计划-v2.md](MacFolder-工作流程与批次计划-v2.md) | 当前施工流程（门禁 0 + 五门禁 + R0–R4 + B0–B8 + A1–A12） |
| [docs/decisions.md](decisions.md) | B0 决策表 D1–D13 |
| [docs/known-issues.md](known-issues.md) | 缺陷登记 KI-001…KI-020 |
| [docs/MacFolder-优化清单-v1.md](MacFolder-优化清单-v1.md) | **本文件** |
| [tools/env-check.ps1](../tools/env-check.ps1) | 环境自检（11 项） |
| [tools/regression.ps1](../tools/regression.ps1) | 批次第 0 步基线回归 |
| [tools/prove-gate-can-fail.ps1](../tools/prove-gate-can-fail.ps1) | 门禁 0 夹具（双向证明） |
| [docs/evidence/ENV-check-20261011-1714.log](evidence/ENV-check-20261011-1714.log) | 环境自检证据 |
| [docs/evidence/R0-regression-20261011-1714.log](evidence/R0-regression-20261011-1714.log) | 基线回归证据 |
| [docs/evidence/R0-gate-proof-20261011-1714.log](evidence/R0-gate-proof-20261011-1714.log) | 门禁 0 证据（PROOF FAIL） |

### 5.2 修改（3 + 2）

| 文件 | 改动 |
|---|---|
| [README.md](../README.md) | 状态段、设计文档段、样板段、目录树、里程碑（A1–A10→A1–A12）、待确认段 |
| [docs/MacFolder-UI样式与交互-v2.md](MacFolder-UI样式与交互-v2.md) | 关联行改指 v2；v1 样板相关说明改为"已删除 + 如何回溯" |
| [docs/液态玻璃原生落地路径备忘-v1.md](液态玻璃原生落地路径备忘-v1.md) | 关联行；`M1-*` → `B1-*` 命名；`设计 §6.3` → **§7.6**；B7 拆分说明 |
| [docs/known-issues.md](known-issues.md) | KI-006/007/008/010/011/016 关闭，KI-013 收敛，表头状态改为逐条维护 |
| `.workbuddy/memory/2026-10-11.md`（git 忽略） | 追加 R0 清理与更正条目 |

### 5.3 删除（11）

`docs/MacFolder-工作流程与批次计划-v1.md` · `docs/MacFolder-UI样式与交互-v1.md` · `design/MacFolder-UI样板-v1.html` · `design/MacFolder-UI样板-v1-01…08-*.png`（8 张）· `design/render.ps1`

### 5.4 迁移 / 升级（1）

`docs/Windows桌面程序文件夹-设计-v1.md` → [docs/Windows桌面程序文件夹-设计-v2.md](Windows桌面程序文件夹-设计-v2.md)（v1 全文 + 18 处更正；git 识别为重命名，历史可追）

### 5.5 临时工件（可清理，等你点头）

`%TEMP%\mf-design-v2-patch.ps1` · `%TEMP%\mf-refs-patch.ps1` · `%TEMP%\mf-status-patch.ps1` · 审查期留下的 `%TEMP%\mf-*` 夹具目录

---

## 6. 维护规则

1. **完成即勾**：每完成一项立刻改 `[x]`，并在同一轮更新 `known-issues.md` 状态 + 证据文件，不攒到最后。
2. **不删项**：取消或延后的项保留 `[ ]` 并写明原因与后续建议（如 KI-017 延后到产品端）。
3. **新增要有出处**：新条目必须来自审查条目 / KI 编号 / 决策编号 / 实测发现之一。
4. **改版新建文件**：本清单改版时新建 `-v2`，不就地覆盖（纯勘误除外）。
5. **与批次计划的分工**：本清单回答"还剩什么、做没做"；[批次计划-v2](MacFolder-工作流程与批次计划-v2.md) 回答"怎么做、门禁怎么判"。

---

*本文件由 R0 产出；随 R1–R4 与 B 批逐条更新。*
