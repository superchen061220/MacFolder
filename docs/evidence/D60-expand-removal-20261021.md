# D60 · 删除 `expand` 字段（KI-197 结案）· 2026-10-21

> 用户裁定：KI-197 的三个选项里选 **① 删字段**。
> 编号说明：**D33–D59 已被历次优化轮次占用**，故新决策编号取 **D60**（决策表里 D1–D32 之后的下一个可用号）。

## 1 改了什么

| 位置 | 变化 |
|---|---|
| `Settings` | 删除 `std::wstring expand`（settings 由 10 字段变 **9**） |
| `FolderConfig` | 删除 `std::wstring expand`（`appearance` 只剩 `grid`） |
| `ParseSettings` / `ParseFolder` | 读侧**容忍**旧键：`settings.expand`、`folders[].appearance.expand`、`folders[].expand` 出现时**忽略**并记一条 `Warn`（含原值） |
| `SettingsToJson` / `ConfigToJsonText` | 写侧**不再输出** `expand`（settings 与 appearance 两处） |
| schema 版本 | **不跳变**（该字段自 D29 起从未影响任何行为，删它不改变结构语义） |
| 设计-v6 | §7.1 JSON 示例删行并加 D60 注；§7.1.1 字段表删 `expand` 行 + 表下 D60 注；§7.1 "每文件夹只能覆盖 grid"；§7.1 FAQ 同步 |
| decisions-v3 | 新增 **D60**；D1 / D28 的状态列补"字段于 D60 删除"指针 |

## 2 门禁（控制组，最终二进制）

```
--test-config   47/0   （其中两条为 D60 新增：旧键被忽略且有日志 / 写出文件里不含 expand）
--test-app      57/0
--test-crash    19/0
--test-widget  260/0
--test-render   94/0
--test-layout   68/0
--test-drop     32/0
--test-undo     23/0
```

门禁 0（破坏模式）：`--test-config-break` exit=2 / `--test-app-break` exit=2 / `--test-crash-break` exit=2。

## 3 破坏验证（证明新断言真的会红）

把 `SettingsToJson` 里重新加回 `o["expand"] = "right"` ⇒ **exit=2**：

```
FAIL S2 写出的文件是 schema 2 + settings + folders
FAIL S4 磁盘上已是 schema 2 + folders[]（且 monitor/expand 已消失）
checks=47 fail=2
```

## 4 真实配置的迁移实测（本机 `%APPDATA%\MacFolder\folders.json`）

| 时点 | settings 键 | 文本里是否含 `expand` |
|---|---|---|
| 升级前（B6 写的） | autostart, coexistWarn, collapseAfterLaunch, **expand**, glassStrength, grid, hotkey, onboardingDone, portable, theme | 是 |
| 升级后（本次启动 + 正常退出落盘） | 同上**去掉 expand**（9 个） | **否** |

条目数（9）与文件夹数（1）不变；日志中出现一条
`ConfigStore: settings.expand 已按 D60 删除，忽略该字段（原值 "down"）`。
备份：`folders.json.pre-d60-backup`（本次前）、`folders.json.bak`（ReplaceFile 自动留的上一版）。

## 5 对后续批次的影响

- **B6b（设置面板）**：面板 10 行里**本来就没有**"展开方向"，无需改 UI；`§7.11` 的表照旧。
- **B7b（主题/细节）**：不再需要为 `expand` 做任何消费。
- 若日后要"向上/向左展开"，那是**新功能**（D1 备选列已评估过代价），届时应新增字段而不是复活这个。
