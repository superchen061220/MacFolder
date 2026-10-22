# MacFolder UI 样式与交互 · v9（iOS 文件夹玻璃对齐 · 增量）

| 项 | 值 |
|---|---|
| 版本 | **v9（增量，只改面板玻璃；其余继承 v8）** |
| 日期 | 2026-10-22 |
| 触发 | 用户：「我要的只是一样的玻璃效果，不是和控制中心一样」「不压暗背景也不模糊处理，这是电脑不是手机，有的东西需要取舍」 |
| 关联 | [UI-v8](MacFolder-UI样式与交互-v8.md)（其余章节仍有效）· [Apple对齐实验 v1](Apple液态玻璃对齐-实验-v1.md) · [decisions-v3 D62](decisions-v3.md) · [known-issues KI-211](known-issues.md) |

> **范围**：本版只改**文件夹展开面板的玻璃材质**。不改布局、尺寸、动画、图标、主题，也**不新增全屏背景层**
> （用户明确：电脑上不压暗/不模糊整个桌面）。

## 1. 面板玻璃（替代 v8 §2 的实现口径）

| 项 | v8（B7a-2 C） | **v9（现行）** |
|---|---|---|
| 折射模型 | Snell 128 采样 + 圆角 SDF | **`liquid-gl@3.0.0`（MIT）** 的 `edgeFactor / offsetAmt / centreBlend`：宽平滑带 + `edge^10` 锐边 + 中心屏蔽 |
| bevel | `bezelWidth` 14 DIP | **bevelWidth .15 × min(面板宽,高)**（社区默认） |
| 位移量 | 0.5×1D 表，soft 上限 ≈36.2px | `refraction .01 + bevelDepth .08` × minDim，最大约 **16px**（275 面板） |
| 圆角 | D2D 圆弧圆角 | **超椭圆（squircle）路径**，半径不变（30 DIP） |
| 边光 | 均匀 `rgba(255,255,255,.34)` 1px | **方向性渐变**：左上 `.55` → 右下 `.08`，1.25px |
| 顶缘高光 | `.55×0.80` → 0，1px | `.55×0.90` → 0，1.25px（squircle 内缩 1px） |
| 底缘 | 无 | **内阴影** 黑 `.22` → 0，1.25px |
| 外投影 | 无 | 向下 2/4px 两层黑 `.08/.04` |
| 外侧柔光 | 无 | 外扩 0.8/1.6px 白 `.06/.02` |
| 玻璃体 | 深色 tint `.30/.16` + 白 `.07` | 同上；**额外冷黑压层从 .24 降到 .06**（保持浅色清透，不做控制中心深色） |
| 色散 | R/B ±6% | 不变 |
| 背景 | 只模糊面板内（抓帧包围盒） | **不变**；不压暗、不模糊面板外桌面 |

> 参数字面值与实现：`src/ui/Renderer.cpp` 的 `AppleFolder` 分支 + `Material.cpp::BuildGlassFieldSmooth`；
> 来源/许可证/哈希：`third_party/liquid-gl/PROVENANCE.md`。

## 2. 与 iOS 文件夹的差异（用户已接受取舍）

| 项 | iOS 26 文件夹 | 本版 | 原因 |
|---|---|---|---|
| 面板外背景 | 整屏模糊 + 压暗 | **保持清晰** | 用户明确：电脑不压暗/不模糊 |
| 图标/名称 | Apple 图标 | Windows 图标/中文名 | 内容不同 |
| 面板材质 | 浅色清透玻璃 + 细亮边 | **同款材质语言** | 本版目标 |
| 展开动画 | 图标放大为面板 | 已有（D29/D30/D57–D59） | 不变 |

**结论**：本版对齐的是「iOS 文件夹面板的玻璃材质」，不是整屏构图；这是用户明确选择的取舍。

## 3. 验收

- `--test-material` **39/0**（社区模型带宽/方向/上限/预算；全链 p50 8.85ms）
- `--test-render` **122/0**（受控 A/B + 社区模型）
- `--test-widget` **260/0**（产品路径现在使用 `AppleFolder` + `BuildGlassFieldSmooth`）
- 十一支门禁全绿；`material-break` / `render-break` 均 exit=2。
- 真机 `--dump-widget` 出图：面板为浅色清透玻璃，桌面不被压暗。

## 4. 回退

`RenderInput::GlassStyle::Default` 仍保留旧路径；把 `FolderWindow` 两处 `in.glassStyle` 改回 `Default`、
把 `BuildGlassFieldSmooth` 改回 `BuildGlassField` 即可逐字节回退到 v8 观感（无需改数据/配置）。
