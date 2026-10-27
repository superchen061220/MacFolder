# KI-231…235 · 鼠标交互不灵敏（2026-10-27）

> **用户上报**：「鼠标交互不灵敏」。
> **结论**：**主因不是性能/时序，而是"鼠标这一侧根本没接线"** —— 设计-v6 §3/§5 明文要求的
> 三个鼠标交互（单击条目启动、滚轮翻页、点名字）在产品里**没有任何消息分支**；
> 启动只存在于键盘（Enter / 1-9）。性能类问题（每帧重排、2s 进程枚举）实测都不是主因。
> **已修**：KI-232 / KI-233 / KI-234 / KI-235（含 3 条新断言 + 3 次单点破坏对照）。

---

## 1. 排查方法与证据来源

| 手段 | 得到什么 |
|---|---|
| 通读 `FolderWindow::WndProc` 全部 `case` | 鼠标消息只有 `LBUTTONDOWN / LBUTTONUP / MOUSEMOVE / MOUSELEAVE / RBUTTONUP`；**无 `WM_MOUSEWHEEL`、无 `WM_LBUTTONDBLCLK`** |
| 交叉核对 `LaunchCell` 的全部调用点 | 只有 `OnKeyDown` 的 `VK_RETURN` 与 `'1'..'9'` 两处 ⇒ **鼠标没有启动路径** |
| 交叉核对设计契约 | 设计-v6 §3「网格里**单击任意项直接启动**」§5「**单击即启动**；Shift+单击=管理员」 |
| 临时插桩（已删） | `RelayoutAndRedraw` 耗时、`ProcessWatcher::Snapshot` 耗时 |
| 门禁 + 单点破坏 | 三条新断言各自的判别力 |

## 2. 根因清单（按影响排序）

| # | 现象 | 代码事实 | 触发条件 |
|---|---|---|---|
| **A（P0，已修 KI-232）** | 点条目 **100% 无反应** | `WM_LBUTTONUP` → `CommitInternalDrag()` → `if (!moved …) { Log「未移动（按点击处理）」; return false; }` —— **只写日志**；`WM_LBUTTONDOWN` 的 Cell 分支日志原文就写着「（启动归 B5 键盘路径）」。`class` 无 `CS_DBLCLKS`，也没有 `WM_LBUTTONDBLCLK` ⇒ **双击同样无效** | 任何"点条目打开程序"的操作 |
| **B（P1，已修 KI-233）** | 面板上**滚轮毫无反应** | `WndProc` 里没有 `WM_MOUSEWHEEL` 分支，消息落到 `DefWindowProc` | 条目超过一页时想翻页 |
| **C（P2，已修 KI-234）** | 点**文件夹名字**没反应 | 收起态窗口矩形 = 块 ∪ 标签（`layout_.widget`），但命中区只判 `layout_.icon`（图形块）⇒ 标签带（95×20px）是**死区**：不展开、不拖动、连日志都没有 | 点图标下方的名字 |
| **D（P2，已登记 KI-231）** | 展开/收起动画期间**所有点击被吞** | `HitTestPart` 在动画期只返回 `Panel`/`None`（KI-194 的刻意设计），`Panel` 的点击分支是"无动作" | 点开图标后 500ms 内继续点条目（手感=没反应，要再点一次） |
| **E（P2，已登记 KI-231）** | 面板开着时**点别的窗口第一下被吞** | `PrepareForInteraction()` **无条件** `SetCapture`（KI-106 的修法），那一击被我们收下用于"收起"（KI-119），目标窗口收不到 | 面板展开状态下点任何其它窗口 / 任务栏 / 桌面 |
| **F（P3，已修 KI-235）** | （潜在）改尺寸不重画 | `wc.style = CS_HREDRAW \| CS_HREDRAW` —— `CS_VREDRAW` 被写成重复项 | 当前 ULW 每帧整幅提交，**不可见**；属笔误 |

### 实测数据（证明"不是性能问题"）
- `RelayoutAndRedraw`（一次重排 = 布局 + 整幅渲染 + ULW 提交）：**21/171 次 ≥3ms**（≈12%），
  最大 46ms（首次建 D2D 纹理/文本布局）；其余均 <3ms ⇒ 常规悬停/拖动不会"跟不上鼠标"。
- `ProcessWatcher::Snapshot()`（UI 线程，展开时一次 + 每 2s 一次）：**2–5ms**；
  它会打断 1 帧，但不是"点不动"的量级（登记为 KI-231 的子项，可后续挪到工作线程）。
- 拖动期每条 `WM_MOUSEMOVE` 都是"整条重排链路"，实测节拍 8–10ms/条（120Hz 显示器），
  没有明显堆积 ⇒ 跟手性本身没问题。

## 3. 修复

1. **KI-232 单击 = 启动**：`WM_LBUTTONUP` 在 `idrag_` 未移动时清状态并
   `LaunchCell(cell, GetKeyState(VK_SHIFT) < 0)`；**按下与抬起必须同一项**（拖到别处松手不算点击）。
   折叠行为沿用既有钩子（`collapseAfterLaunch`）。
2. **KI-233 滚轮 = 翻页**：新增 `WM_MOUSEWHEEL`；闸门与键盘同口径（生长/收缩期间不翻页，
   否则 `SetPage` 会把生长直接落定 = "抽一下"）；只按方向翻，不看 `delta` 幅度（高精度滚轮单次可能 <120）。
3. **KI-234 命中区 = 块 ∪ 标签**：收起态改用 `layout_.widget`（= 收起态窗口矩形）。
4. **KI-235**：`CS_HREDRAW | CS_VREDRAW`。

## 4. 验证

**门禁**：widget **293 (新 +3)** / render 152 / layout 68 / material 39 / settings 71 /
drop 38 / undo 23 / config 68 / app 57 / crash 19 / capture 34 —— **全 fail=0**。

**单点破坏对照**（每次只破坏一处、其余还原）：

| 破坏 | 结果 |
|---|---|
| `if (!wasDrag)` → `if (false && !wasDrag)` | 仅 `KI-232 …lastLaunched=8 期望=2` **红**，其余绿 |
| `WM_MOUSEWHEEL` 开头加 `return 0` | 仅 `KI-233 …page=0→0` **红** |
| 命中区改回 `layout_.icon` | 仅 `KI-234 …命中=0` **红** |

三条断言全部走**真实消息路径**（`PostMessage` 到本窗口 + 就地泵），不注入系统级输入（附录 C 第 1 条）。

## 5. 未修（需要裁决，不是实现细节）

- **D 动画期吞点击**：KI-194 是为了防止"点原图标位置误命中 cells[4] 启动条目"才把动画期
  整体降级成 `Panel`。可选方案：**把点击排队到动画结束执行**（`pendingClick_`），
  代价是"点一下，0.3 秒后才启动"，且要处理排队期间用户又点了别处。需产品裁决。
- **E 捕获吞第一击**：这是"面板外点击收起"在 Win32 上的固有代价（KI-106/KI-119 已两轮定论）。
  可选方案：在 `WM_LBUTTONDOWN`（窗外）收起后**把这一击转发给落点窗口**
  （`WindowFromPoint` + `PostMessage` 重放），代价是有重放风险（可能触发两次动作）。
  需真机试用后再定，不能只改代码。
