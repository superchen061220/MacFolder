# MacFolder 苹果原生质感玻璃与 UI 深度优化实施计划

**Goal:** 在线性光清澈水晶玻璃基础上，分四阶段落地超椭圆方向悬浮阴影、双尺度模糊透镜、随动边缘镜面光、图标悬停渐入/按压弹簧回弹、分页点渐现、收起态 3×3 图标归一化、自适应字影以及设置弹窗与气泡磨砂玻璃统一。

**Architecture:** 先冻结公共接口头（`Backdrop.h`、`GlassShader.h`、`GpuGlass.h`、`Renderer.h`），再按严格不相交文件所有权拆分为三条并行执行线（Track A 玻璃与光影、Track B 文件夹 UI 与微交互、Track C 设置窗与气泡玻璃），最后统一编译双构建、补齐回归门禁并导出优化前后截图对照。

**Tech Stack:** C++20 / MSVC / CMake+Ninja / Win32 Layered Window / Direct2D / DirectWrite / D3D11 HLSL (`GpuGlass`) / WIC

**Spec:** `docs/superpowers/specs/2026-12-29-apple-native-glass-ui-design.md`

## Global Constraints
- 不压暗、不模糊面板外桌面（UI-v9 / D62）；外投影严格位于现有 `10 DIP` 留边内且不侵入玻璃主体。
- 收起态静置 `0%` CPU；所有交互微动画与随动光影仅在活跃期驱动，收敛后立即停表释放定时器。
- CPU（`GlassShader.cpp`）与 GPU（`GpuGlass.cpp`）着色语义一致，且默认零偏移态（`lightShiftDeg = 0`、`hoverAlpha = 1`、`pressScale = 1`）保持既有全部 13 支正例门禁与 3 支破坏组行为兼容。
- Release 与 slim 双构建 `/W4` 零警告，`check-build-modes.ps1` 通过。

## Review Focus
1. **外阴影边界与裁切**：96/120/144/192 DPI 下超椭圆双层方向阴影不得越出窗口缓冲边界或侵入面板内部，透明外缘保持平滑。
2. **双尺度背板缺失/尺寸不等兜底**：当 `sharpBgra == nullptr` 或探针仅提供单张背板时，CPU/GPU 路径必须无缝退化为单纹理采样，绝不越界读内存。
3. **悬停/按压缩放边界与定时收敛**：按压 `0.94×` 缩放与悬停渐入不得污染格外部像素（满足 `PagingAndHover` 格外 diff ≤ 2），且窗口失焦/收起/鼠标离开时必须归零停表防泄漏。
4. **3×3 图标归一化极端输入**：全透明图标、1px 噪点图标、高长宽比异形图标必须安全回退原始边界，且放大上限受限（≤ `1.35×`）不发糊，且仅按图标内容哈希缓存一次。
5. **设置弹窗与气泡门禁兼容**：半透明磨砂底仍须保证气泡中心 `α ≥ 200`、设置窗 `(0,0)` 透明 `α < 8`、高对比度文字与 `UpdateLayered()` 完整无残影。

---

### Task 0: 冻结共享接口头（由主控或单步先落地）

**Files:**
- Modify: `src/ui/Backdrop.h`
- Modify: `src/ui/GlassShader.h`
- Modify: `src/ui/GpuGlass.h`
- Modify: `src/ui/DesktopBackdrop.h`
- Modify: `src/ui/Renderer.h`

**Interfaces:**
- `BackdropView` 新增可选字段：`const uint8_t* sharpBgra = nullptr; int sharpW = 0; int sharpH = 0; int sharpStride = 0;`（默认空，完全向后兼容）。
- `DesktopBackdropResult` 新增：`std::vector<uint8_t> sharpBgra; int sharpW = 0; int sharpH = 0;`（轻模糊边缘清晰层，与主模糊共享 `screenRect`）。
- `PlateSpec` 新增：`float lightShiftDeg = 0.0f;`（默认 0，范围 clamp `[-28, 28]`）。
- `GpuGlassParams` 与 `GlassCB`：保持 128B 对齐，使用既有 `lightAngleDeg` 叠加 `lightShiftDeg`，并支持绑定可选第二纹理 `sharpBg`（`t1`，缺省时绑定 `gBg`）与标志位 `hasSharpBg`（存入 `GlassCB` 空闲分量或复用标志）。
- `RenderInput` 新增（均为向后兼容默认值）：
  - `float lightShiftDeg = 0.0f;`
  - `float hoverAlpha = 1.0f;`
  - `float pressScale = 1.0f;`
  - `int pressAnimIndex = -1;`（默认 -1；当 `pressIndex < 0` 但松手回弹未结束时用于指示正在回弹的格子）

---

### Task 1 (Track A): 玻璃光影层升级（超椭圆方向阴影 + 双尺度透镜模糊 + 随动镜面光）

**Files (Exclusive Ownership):**
- Modify: `src/ui/Renderer/Geometry.cpp`
- Modify: `src/ui/DesktopBackdrop.cpp`
- Modify: `src/ui/GlassShader.cpp`
- Modify: `src/ui/GpuGlass.cpp`
- Modify: `src/ui/Renderer/PanelContainer.cpp`
- Modify: `src/ui/Renderer.cpp`
- Modify: `src/probe/ProbeRender/Theme.cpp`（追加 Track A 回归断言）

**Steps:**
- [ ] **Step 1:** 改造 `Geometry.cpp::DrawOuterShadow`：通过 `rt->GetFactory(&factory)` 获取 `ID2D1Factory`，用 `MakeSquirclePath` 构建与玻璃本体曲率完全一致的超椭圆双层方向阴影——① 贴边接触阴影（极薄 `0.8~1.5px`、向下偏 `0.5*scale`）；② 向下偏移的环境扩散阴影（向下偏移 `1.5~4.5*scale`、外扩严格控制在 `margin` 内、平滑高次衰减），并用 `PushLayer` 或外环绘制保证绝不侵入 `base` 内部。
- [ ] **Step 2:** 改造 `DesktopBackdrop.cpp::BuildDesktopBackdrop`：在 `Downscale2` 裁剪后先做轻度柔化（`sigma ≈ 2.2 DIP`）保存为 `sharpBgra`（`sharpW/sharpH`），再继续主模糊生成 `bgra`，无额外抓屏开销；`FolderWindow` 传递 `BackdropView` 时透传 `sharpBgra`（在 Track B 或同步接线）。
- [ ] **Step 3:** 改造 `GlassShader.cpp` 与 `GpuGlass.cpp`：
  - 将 `PlateSpec::lightShiftDeg`（clamp `[-28, 28]`）叠加到 `lightAngleDeg` 与弧形高光偏移，实现克制的随动边缘高光；
  - 当提供 `sharpBgra` 时，按像素距边缘透镜带权重（外缘厚边折射带高权重、中心区低权重）在线性光空间混合主模糊与轻模糊纹理，拉开苹果液态玻璃“中心柔润、边缘透镜清晰带纹理”的立体厚度感；
  - 校验全部既有色彩/亮度/色散门禁（暗底 18、亮底 235、灰 160、暖色、opacity=0.68、GS-03）完全通过。
- [ ] **Step 4:** 在 `PanelContainer.cpp` 将 `in.lightShiftDeg` 传入 `PlateSpec`（并随 `lightShiftDeg` 量化步长纳入贴图缓存 key 避免无效重算，形变期间仅轻量叠加不重算整图）。
- [ ] **Step 5:** 在 `ProbeRender/Theme.cpp` 增加回归断言：验证 `lightShiftDeg=0` 确定性、`lightShiftDeg=+20` 产生预期边缘高光重心移动、双尺度 `sharpBgra` 在边缘带提高局部纹理对比同时保持中心通透安全区间。

---

### Task 2 (Track B): 文件夹 UI 与微交互抛光（悬停渐入/按压弹簧回弹 + 分页点渐现 + 3×3 归一化 + 自适应字影）

**Files (Exclusive Ownership):**
- Modify: `src/ui/FolderWindow.h`
- Modify: `src/ui/FolderWindow/HoverAndFeedback.cpp`
- Modify: `src/ui/FolderWindow/Animation.cpp`
- Modify: `src/ui/FolderWindow/Messages.cpp`
- Modify: `src/ui/FolderWindow/Presentation.cpp`
- Modify: `src/ui/FolderWindow/Backdrop.cpp`（透传 `sharpBgra` 到 `BackdropView`）
- Modify: `src/ui/Renderer/ExpandedItems.cpp`
- Modify: `src/ui/Renderer/CollapsedPreview.cpp`
- Modify: `src/ui/Renderer/FrameDispatch.cpp`
- Modify: `src/ui/Renderer/ResourceCache.cpp` & `src/ui/Renderer/Impl.h`（缓存图标有效视觉包围盒）
- Modify: `src/probe/ProbeRender/PagingAndHover.cpp` & `src/probe/ProbeRender/StateMatrix.cpp`（追加 Track B 回归断言）

**Steps:**
- [ ] **Step 1:** 在 `FolderWindow` 增加轻量微交互状态（`hoverAlpha_`、`hoverFadeTarget_`、`pressScale_`、`pressScaleVel_`、`pressAnimIndex_`、`lightShiftDeg_`、`lightShiftTarget_`），仅在变化时启动轻量 16ms 定时器（复用已有微动画通道或独立定时 ID），收敛后（残差 `< 0.004`）立即 `KillTimer` 保证静置 0% CPU；收起/失焦/离开时立刻平滑归零并停表。
  - 鼠标在面板内移动时，根据相对中心归一化 X/Y 坐标计算克制的 `lightShiftTarget_`（范围 `±16°`）；展开进度动画期叠加微幅扫光（`±10°` 随进度收归 `0°`）。
  - 悬停进出平滑过渡 `hoverAlpha_`（~110ms）；按下时目标缩放 `0.94f`，松手时以阻尼弹簧（复用 `Animator` 弹簧公式思路，ζ≈0.72, ω≈26）平滑回弹至 `1.0f`。
- [ ] **Step 2:** 在 `ExpandedItems.cpp` 升级展开态渲染：
  - 悬停/按压胶囊按 `in.hoverAlpha` 平滑渐变，叠加苹果风柔和玻璃白高亮底 + 极细方向内亮边；按压/回弹格以格中心为原点应用 `in.pressScale` 缩放并严格 `PushAxisAlignedClip` 在格内（保证格外部像素 diff = 0）；
  - 分页点取消 `p >= 0.999` 硬切，改为 `p ∈ [0.72, 1.0]` 平滑淡入（带 `3 DIP` 轻柔上浮归位），活动点升级为精致胶囊柔光形态；
  - 标题与项名称在浅色主题下采用柔和自适应字影（减弱发黑重影、保证可读性）。
- [ ] **Step 3:** 在 `CollapsedPreview.cpp` 与 `ResourceCache.cpp` 升级收起态 3×3：
  - 解码图标时计算并缓存有效非透明包围盒（`alpha > 16`），绘图时将有效区域居中归一化到统一目标占空比（放大上限 `1.35×`，无有效像素时回退整图），让 Windows 异形图标排布整齐如 iOS 原生文件夹；
  - 第 9 格 `9+` 角标改用轻盈半透明磨砂微胶囊，保持 `StateMatrix` 对齐与尺寸契合；
  - 底部标题文字使用自适应柔化字影。
- [ ] **Step 4:** 在 `PagingAndHover.cpp` / `StateMatrix.cpp` 增加回归断言：验证 `hoverAlpha=0.5` 中间态、`pressScale=0.94` 格内变化且格外 diff ≤ 2、`expandProgress=0.85` 分页点渐现、以及异形留白图标在 3×3 中归一化后占空比提升。

---

### Task 3 (Track C): 设置弹窗与提示气泡统一苹果磨砂玻璃材质

**Files (Exclusive Ownership):**
- Modify: `src/ui/SettingsWindow.cpp`
- Modify: `src/ui/Renderer/BubbleAndText.cpp`
- Modify: `src/probe/ProbeSettings.cpp`
- Modify: `src/probe/ProbeRender/Overlays.cpp`

**Steps:**
- [ ] **Step 1:** 升级 `SettingsWindow.cpp::Paint()`：
  - 用 `MakeSquirclePath`（经 `Geometry.h`）替代普通圆角矩形，构建苹果 macOS 风格半透明磨砂面板底（浅色 `α ≈ 0.88` 顶部微亮柔和垂直渐变，深色 `α ≈ 0.86` 炭雾玻璃渐变），叠加外层轻柔方向阴影（在现有圆角留边内且保证 `(0,0) α < 8`）、1px 方向镜面亮边（左上亮→右下柔）与极淡内亮线；
  - 分组卡片改用柔和半透明磨砂层、分隔线改极细低对比发丝线、滑块与分段控件增加精致高光微阴影与胶囊手感，不改变任何既有控件坐标与命中区。
- [ ] **Step 2:** 升级 `Renderer/BubbleAndText.cpp::RenderBubble`：
  - 同步为超椭圆柔和半透明磨砂玻璃底（保持中心 `α ≥ 212` 满足 `Overlays` 的 `α ≥ 200` 门禁），叠加细方向亮边与顶部柔和玻璃光泽带，保持高度 29 / 144 DPI 43–45 / 截断宽 140 / 逐字节确定性。
- [ ] **Step 3:** 在 `ProbeSettings.cpp` 与 `Overlays.cpp` 补充断言，验证设置窗磨砂玻璃半透明 alpha 区间、高光边渲染及气泡磨砂玻璃样式在浅/深色下全部通过。

---

### Task 4: 双构建验证、全量门禁、优化后截图对比与文档同步

- [ ] **Step 1:** 运行 `tools\build-b1.cmd Release` 与 `tools\build-b1.cmd slim`，确认 `/W4` 零警告。
- [ ] **Step 2:** 运行 `pwsh -NoProfile -File tools\recheck\check-build-modes.ps1` 与全量门禁（`run-gate.ps1` 含 13 支正例 + 3 支破坏组 + `probe-gpu-glass`），确保全绿。
- [ ] **Step 3:** 对齐优化前基线目录导出 `after` 截图（`--dump-widget`、`--test-render`、`--test-settings`、`--probe-glass-snapshot`），合成可视化对比图供用户直观看效。
- [ ] **Step 4:** 更新 `docs/current-status.md` 记录本次苹果原生质感升级快照与校验结果，并执行最终 `git status` / `git diff --stat` 核查。
