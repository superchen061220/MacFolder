# MacFolder Apple Liquid Glass 观感保真升级设计（2026-12-29）

## 1. 背景与目标

上一轮（`crystal-glass` + `apple-native-glass-ui`）已解决线性光色彩保真、零冷蓝偏色、双尺度背板与基础随动光向，但实机观感仍偏向“通透磨砂卡片”，距离苹果 iOS 26 / macOS 26 Tahoe **Liquid Glass** 的厚玻璃水滴透镜质感存在四处关键差距：

1. **折射边缘重影**：默认 `glassOpacity = 0.68` 使整块玻璃（含 22 DIP 折射边带）透出约 32% 未弯曲的原始桌面，削弱实心透镜把壁纸掰弯的物理感。
2. **边缘折射曲率偏平、清晰度偏软**：现有 `LensProfile` 弯曲偏温和，边缘锐层上限 `0.64 × edgeT²` 且默认模糊 σ 偏大，折射壁纸轮廓不够锐利饱满。
3. **高光边均匀且中心偏白雾**：现有 `RimAlphaAtDir` 在直边铺展较宽，表面仍有较明显的斜向白纱光晕，缺乏苹果标志性的“斜对角（左上主光 + 右下反光）极细角部聚光锐边”与内侧厚度暗槽反差；色散全周较均匀，未向高曲率角部集中。
4. **动态液态感克制**：随动光向按 1.5° 量化略显阶梯感，展开/收起形变缺少液态表面张力与光斑流动，GPU 路径未补齐双尺度锐层与动态光向同步。

## 2. 方案选型（Approaches）

- **方案 A（采用）：CPU/GPU 同源光学重构 + 边带密封消重影 + 连续微动态**
  - 在既有 `GlassShader.cpp` / `GpuGlass.cpp` / `Theme.cpp` / `DesktopBackdrop.cpp` 管线上，不新增重型多趟 RenderTarget，通过光学解析公式升级实现：① 折射边带平滑密封 alpha（消除重影、保留中心 `glassOpacity` 真实透射）；② 饱满凸面水滴弯月折射 + 更高锐层混合 + 角部聚焦色散；③ 收薄中心白雾 + 极细斜对角角部聚光镜面边 + 贴边厚度暗槽；④ 0.35° 连续随动光向 + 形变期铃形张力（两端点严格归零）。
  - 优点：零新增依赖、守住 120Hz 形变预算与静置 0% CPU、兼容全部设置滑块及既有门禁契约。
- **方案 B（否决）：重写多趟 GPU 光线步进 / 实时抓屏模糊**
  - 违背 D74 不读屏与轻量资源（A4 ≤40 MiB / 静置 0% CPU）硬约束，且引入跨显卡兼容性风险。

## 3. 具体视觉与工程设计

### 3.1 折射边带密封（消重影、保留中心真透）
- 当有背板（`hasBg`）时，在 `GlassShader.cpp` 与 `GpuGlass.cpp` 输出 alpha 时引入边带密封项：
  - `bevelSeal = Smoothstep(0.08, 0.78, edgeT) * 0.94 * Clamp01(a0 / 0.35)`
  - `a = cov * (a0 + (1 - a0) * max(rimA, bevelSeal))`
- **效果**：边缘折射带平滑封至 ~96%–100% 实心折射（无未弯曲壁纸重影），面板中心 `edgeT = 0` 严格维持 `a = spec.opacity`（滑块与 `120 < A < 220` 契约完全保持）。

### 3.2 水滴弯月折射、双尺度锐层与角部色散
- `Theme.cpp`：
  - `lens.bandDip = 20.0 + s * 10.0`（默认 0.5 → `25.0 DIP`）
  - `lens.peakDispDip = 13.5 + s * 7.5`（默认 0.5 → `17.25 DIP`）
  - `lens.chroma = 0.042 + s * 0.056`（默认 0.5 → `0.070`）
  - `FrostForBlur`：`blurSigmaDip = 10.5 * b²`（默认 0.6 → `3.78 DIP`，中心更清澈）、`saturate = 1.00 + 0.18 * b`（默认 `1.108`）。
- `DesktopBackdrop.cpp`：
  - `sharpSigmaDip = clamp(sigma * 0.14, 0.55, 1.35)`；当 96 DPI 半分辨率下 `sharpRadius == 0` 且主模糊 `radius >= 1` 时，直接以未再模糊的半分辨率 `crop` 作为 `sharpBgra`，确保边缘弯折壁纸纹理锐利。
- `GlassShader.cpp` / `GpuGlass.cpp`：
  - `LensProfile(t, falloff, edge)`：结合 `corner4 = 4 * nx² * ny²`，构造“中心严格零位移 + 饱满圆角肩峰 + 贴边陡峭水滴唇”的凸面弯月位移剖面。
  - 双尺度混合提高至 `sharpMix = 0.86 * pow(edgeT, 1.35)`（中心恒 0，边缘保留最高 86% 清晰纹理）。
  - 局部色散：`localChroma = chroma * (0.45 + 0.90 * edgeT² + 0.95 * corner4)`，色散主要在陡峭边缘与四角圆弧闪现，直边内侧保持干净。

### 3.3 极细斜对角聚光镜面边、厚度暗槽与纯净中心
- **纯净中心**：将中心白纱与面反射收敛为 `veil = clamp(0.28 * tintA + 0.07 * reflection)`，去掉大面积塑料感斜向白雾；核验暗底 18 亮度落在 `(38, 70)`、亮底 235 落在 `(175, 216)`、中性灰 160 零色偏。
- **斜对角聚光镜面边（`RimAlphaAtDir`）**：主光（默认左上 `-135°`）与对角反光（右下 `+45°`）按更锐利的瓣形（`pow(ndl, 2.2)` / `pow(back, 2.6)`）并叠加 `corner4` 角部聚光；最外圈增加约 1.2px 刀锋级高光亮边，非迎光直边柔弱收细，摆脱“均匀白框”。
- **内侧厚度暗槽与焦散**：紧贴外亮边内侧（`d ∈ [1.1, 3.6]`）形成克制的光学折射暗槽（`keep >= 0.72`），与外侧锐利亮边构成玻璃厚壁立体反差；菲涅尔掠射光与角部对角焦散按 `corner4` 聚拢。

### 3.4 流畅液态微动态与 GPU 同源
- `HoverAndFeedback.cpp`：指针随动光向扩至 `±22°`（`nx * 18 - ny * 8`），微动触发阈值降至 `0.15°`。
- `PanelContainer.cpp`：随动光向量化步长由 `1.5°` 细化至 `0.35°`；形变动画中段叠加 `sin(π * morphT)` 铃形液态张力（折射峰值最高 +18%、光向轻摆 +8°），首末帧（`morphT = 0 / 1`）严格归零。
- `GpuGlass.cpp` / `GpuGlass.h` / `Presentation.cpp`：HLSL 着色器与 CPU 逐项同源，默认 `lensSharpMix = 0.86f`（无锐层时自动退化 0），并在 GPU 提交路径补传 `lightShiftDeg` 与 `sharpBackdrop`。

## 4. 约束与验收标准
- 现有全部回归断言保持全绿（`test-render`、`test-widget`、`test-material`、`probe-glass-snapshot`、`probe-gpu-glass`、`check-build-modes.ps1`），双构建 `/W4` 零警告。
- 新增 3 项针对性断言（边带密封消重影、斜对角角部镜面聚光、角部色散增强），并通过 `--probe-gpu-glass` 与 `--test-render` 产出对照 PNG 人工肉眼复核。
- 非目标：不引入抓屏/DWM 读屏、不改动设置界面布局与滑块范围、不牺牲静置 0% CPU 特性。
