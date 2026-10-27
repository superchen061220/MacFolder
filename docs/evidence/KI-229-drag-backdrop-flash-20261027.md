# KI-229 · 拖动小窗时玻璃背景闪动（2026-10-27）

> **现象**：按住收起态小窗（图标块）拖动时，玻璃体每 ~0.12 s 整块"闪"一次 ——
> 玻璃背景（背板）出现一帧、又消失，明暗与内容同时跳。
> **结论**：不是渲染时序/合成层问题，是**背板被反复作废、补抓被节流吞掉**造成的
> `hasBg` 8Hz 翻转。**已修**（P0 两处 + 探针断言）。

---

## 1. 触发链路（修前，`src/ui/FolderWindow.cpp`）

| 步骤 | 位置（修前行号） | 行为 |
|---|---|---|
| ① | `2663` WM_MOUSEMOVE | 每帧 `RelayoutAndRedraw()`(`2697`) + `FollowBackdrop()`(`2698`) |
| ② | `1572` `RelayoutAndRedraw()` | `SetWindowPos`(1681) → `UpdateLayeredContent`(1691) → **`MaybePrewarmBackdrop()`(1692)** |
| ③ | `701` `MaybePrewarmBackdrop()` | 收起态每帧进入（只挡 `expanded_`/`anim_.running()`，**不挡拖动**）；面板几何每帧变 ⇒ `geomChanged` 恒真 |
| ④ | `721-730` | `if (geomChanged \|\| 中心距>40px) backdropCur_.reset();` ⇒ **每帧清空背板** |
| ⑤ | `809` | `StartBackdropCapture` 有 **120ms 节流** ⇒ 绝大多数帧的补抓被吞 |
| ⑥ | `2366` `kBackdropMsg` | 每 ~120ms 才到了一个背板 → 只重画**一帧** |
| ⑦ | — | 下一帧 ④ 又清空 ⇒ 回到 ①，形成 8Hz 占空比 1/15 的频闪 |

`GlassShader.cpp:343` 把"有没有背板"直接映射成两套材质端点：

```cpp
const float a0 = hasBg ? spec.opacity : look.tint.baseAlpha;   // 0.68 / 0.24(+中性底)
```

⇒ `hasBg` 每抖一次 = 不透明度差 2–3 倍 **且** 色源从"壁纸像素"换成"中性底色" = 整块跳变。

## 2. 日志证据（真实拖动，`%APPDATA%\MacFolder\MacFolder-20261027.log`）

11:33:45.548 → 11:33:49.362（一次 3.8s 拖动）：

| 指标 | 实测 |
|---|---|
| `relayout` 行 | **919**（≈460 帧，120Hz） |
| `D77b: 请求宿主快照 321x321（预热）` | **30** 次（≈127ms 一次 = 节流值） |
| 单次耗时 | **0 ms**（命中全屏缓存，只裁剪） |

推理链：`（预热）` 这行**只有**走完 `if (geomChanged) prewarmTried_ = false;` 才可能打印，
而 `geomChanged == true` 的唯一来源是面板矩形变了 —— 同一帧 `721-730` 就执行了
`backdropCur_.reset()`。即：**每 127 ms 清空一次，中间 ~14 帧没有背板。**

## 3. 修复

1. **`MaybePrewarmBackdrop()` 开头 `if (drag_.active) return;`**
   拖动期间的背板跟随只由 `FollowBackdrop()` 负责（56 DIP 提前量 + 覆盖判定 + 到达即替换）。
2. **作废判据从「几何变了 / 中心距 > 40px」改成「旧背板与当前面板完全不相交」**
   背板是**屏幕坐标对齐**的（采样按 `panelScreen − bd.screenRect`），位置变不会错位，
   只会在越界处 clamp 到边缘 —— 「宁可边缘拉丝一帧，也不要整块消失」。
   （原 KI-212/213 "位置变了必须作废" 的意图是"别拿错位置的桌面去采样"，
   那条在屏幕坐标口径下本就不成立，真正需要作废的只有"完全画不到"。）
3. **`FollowBackdrop()` 的覆盖判定改看"已到手"的 `backdropRect_`**，不再看"请求过"的
   `backdropWantRect_`（请求可能还在飞/被丢弃；且它的 margin 与预热口径不同 ⇒
   旧写法在拖动时几乎恒判"未覆盖"，退化成心跳）。
4. **观测**：新增 `backdropDrops_`（作废次数）与 `backdropMissFrames_`（断流帧 ≈ 用户看到的
   闪动次数）；拖动结束时打一行 `KI-229: 拖动结束 → 背板作废 N 次 / 断流 M 帧`。

## 4. 门禁（本轮，修复态）

| 门禁 | 结果 |
|---|---|
| `--test-widget` | **290 / fail=0**（新增 KI-229 两条） |
| `--test-render` | 152 / fail=0 |
| `--test-layout` | 68 / fail=0 |
| `--test-material` | 39 / fail=0 |
| `--test-settings` | 71 / fail=0 |
| `--test-drop` / `--test-undo` | 38 / 23，fail=0 |
| `--test-config` / `--test-app` / `--test-crash` | 68 / 57 / 19，fail=0 |
| `--test-capture` | 34 / fail=0 |

**破坏对照（证明断言有判别力）**：把旧判据 `if (geomChanged || !IntersectRect(...))` 放回去
⇒ `作废次数=1` / `仍在=0`，两条 KI-229 断言**双红**（`checks=290 fail=2`）；
逐字节还原后回绿。

> ⚠ 夹具关键点：`SeedBackdropForTest()` 必须**同时**把 `prewarmPanelRect_` 置成当前面板、
> `prewarmTried_ = true`，否则 `geomChanged` 在探针里恒为 0（探针不注入抓帧服务、也不发预热请求），
> 断言会变成"永远绿"。实测：不加这两行时，旧判据放回去也照样绿。

## 5. 范围与遗留

- **会闪**：拖动收起态小窗；`DragBy()` 探针路径（同一条代码路径）；收起动画落定那一帧。
- **不会闪**：展开态静止/悬停/翻页（`expanded_` 直接 return）；展开/收起动画期（`anim_.running()` 直接 return）。
- **刻意不改**：`if (capture_)` 读取判据。改成 `capture_ || desktopSvc_` 会让 `--test-widget`
  的玻璃吃到真实桌面快照（该探针不注入 CaptureService），当场翻红 2 条像素断言
  （D48 文字偏移、"长名称不越出格底"）。遗留：产品里 CaptureService 启动失败会让 D77 快照
  背板进不了渲染器 —— 属另一件事，要改得同时给探针注入服务并重定基线。
- **观察项（未动）**：拖动期 `plateTile`/`plateBmp` 因 `sameScreen`（屏幕坐标）判据每帧重建；
  这是"背板屏幕对齐"的必然代价，要省只能换呈现路径（位移着色器），不在本 bug 范围。
