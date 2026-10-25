# C1 · 桌面宿主快照探针（2026-10-25）

| 项 | 值 |
|---|---|
| 目的 | 验证 `PrintWindow(Progman/WorkerW)` 能否作为“面板背后的壁纸+图标”源，从而在**不改 D74** 的前提下做 v5 的背景模糊 |
| 命令 | `build\bin\MacFolder.exe --probe-desktop-snapshot=snapshot-out` |
| 环境 | Windows build **26340.9767**，单显示器 **1920×1200**，DPI 感知已开 |
| 结论 | **PASS**（PrintWindow 非黑 / 标记窗被排除 / 同帧 BitBlt 能看到标记） |

## 机器判定（report.txt 摘要）

```
monitors=1  monitor[0]=0,0,1920,1200 primary
host[0] Progman 0,0,1920,1200 DefView=1
host[1..11] WorkerW 0,0,170,47 DefView=0   （与桌面无关，全黑 0/1000）

progman print=1 flags=2 size=1920x1200 nonblack=996/1000 mean=178
progman-with-marker magenta=0  nonblack=996/1000
marker-blt magenta=33600        （240×140 = 33600，标记确实在屏上）

verdict=PASS print=1 marker-excluded=1 marker-on-screen=1
```

## 这证明了什么

- `PrintWindow(Progman, PW_RENDERFULLCONTENT)` 拿到了**壁纸 + 桌面图标**（非黑、平均亮度 178）。
- 标记窗是 **owner=Progman、topmost、240×140 品红窗**（模拟挂件）：
  - 在 Progman 快照里 **品红像素 = 0** ⇒ 宿主快照不包含我们的顶层窗；
  - 同一时刻 BitBlt 整屏 **品红 = 33600** ⇒ 标记确实显示在屏上。
- ⇒ **不需要 `WDA_EXCLUDEFROMCAPTURE`**，窗口仍能被截图/录屏；D74 不被破坏。

## 边界与风险（落地前必须处理）

1. **单屏验证**：多显示器时 Progman 可能只覆盖主屏，或 WorkerW 每屏一个；需要按显示器拼/选宿主。
2. **静态快照**：壁纸切换、图标增删/移动、动态壁纸（Wallpaper Engine 等）会过期；需要事件 + 低频刷新（例如展开/移动/1s）。
3. **性能**：1920×1200 的 PrintWindow 成本未计时；落地前测 p50/p95，避免拖慢展开。
4. **隐私范围**：只读“壁纸 + 桌面图标”，不读其他应用窗口；但仍属于屏幕内容，需在设置/文档中写清。
5. **不是整屏**：其他应用窗口都在挂件上层，不会出现在它背后；若未来挂件不再 owner=Progman，此前提失效。

## 下一步（未施工）

- `DesktopSnapshot` 服务：PrintWindow + 缓存 + 刷新策略；
- 喂给现有 `BackdropView`，走 `ComposeGlass` 的 `hasBg=true` 路径；
- v5 观感：`refract/chroma = 0`、`blur` 可调、软边光、`opacity≈0.9`；
- 门禁：新增快照源断言；更新 render/material/widget 的像素基线；
- 回退：一个开关切回 D74 的 `hasBg=false`。

> 证据 PNG 未入库（含用户桌面壁纸/图标，属个人屏幕内容）；需要时本机重跑探针即可复现。
