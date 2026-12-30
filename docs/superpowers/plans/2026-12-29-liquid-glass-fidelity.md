# Apple Liquid Glass Fidelity Upgrade Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Upgrade MacFolder's CPU and GPU glass pipeline to match Apple iOS 26 / macOS 26 Liquid Glass with solid zero-ghosting beveled refraction, crisp dual-scale edge clarity, diagonal-corner specular catchlights, and fluid micro-motion.

**Architecture:** Refine the shared optical parameters in `Theme.cpp` and sharp-layer generation in `DesktopBackdrop.cpp`, upgrade the unified pixel math in both `GlassShader.cpp` (CPU) and `GpuGlass.cpp` (D3D11 HLSL) for parity, wire finer dynamic light/morph tension in `PanelContainer.cpp` / `HoverAndFeedback.cpp` / `Presentation.cpp`, and lock behavior with new pixel-level assertions in `ProbeRender/Theme.cpp`.

**Tech Stack:** C++20, MSVC (`/W4` zero warnings), Win32 / Direct2D / Direct3D 11 HLSL (`ps_5_0`), CMake + Ninja.

**Spec:** `docs/superpowers/specs/2026-12-29-liquid-glass-fidelity-design.md`

## Global Constraints

- Dual build (`tools\build-b1.cmd Release` and `tools\build-b1.cmd slim`) MUST compile with zero `/W4` warnings and pass `tools\recheck\check-build-modes.ps1`.
- Preserve existing probe bounds: dark bg `18` center luma ∈ `(38, 70)`, bright bg `235` center luma ∈ `(175, 216)`, neutral gray `160` `|B-R|≤4` and `|G-R|≤4`, warm `(240,170,90)` `R>G>B` and `R-B>90`, `glassOpacity=0.68` center alpha ∈ `(120, 220)`, center zero-refraction and zero-sharp-diff (`≤1`), `lightShiftDeg=0` deterministic.
- Static/idle CPU usage remains 0%; morphing skips dual-scale sharp sampling to preserve 120Hz frame budget; no screen-scraping / DWM readback.
- Do not touch unrelated uncommitted files in the workspace.

## Review Focus

- **Low `glassOpacity` slider (`0.35`)**: `bevelSeal` scales by `Clamp01(a0 / 0.35f)` while center stays `a0`, so dragging opacity low still clearly reduces opacity (`dOp >= 500`) without opaque artifacts when `a0 → 0`.
- **Fallback without backdrop (`hasBg == false`)**: `bevelSeal` must stay `0` so no-backdrop fallback keeps translucent `look.tint.baseAlpha` and `GS-04` (`bareUnchanged`) holds byte-for-byte.
- **96 DPI half-res sharp layer (`sharpRadius == 0`)**: When `radius >= 1` and `sharpRadius == 0`, `DesktopBackdrop.cpp` must still populate `sharpBgra` from `crop` instead of leaving `sharpBgra` empty.
- **Morph endpoints (`morphT = 0` or `1`)**: `sin(pi * morphT)` tension must be strictly `0.0f` at endpoints so collapsed/expanded resting frames and `MorphContinuity` probes remain exact.
- **CPU vs GPU parity**: `GpuGlass.cpp` HLSL must mirror every formula change in `GlassShader.cpp` (`LensProfile`, `localChroma`, `sharpMix`, `bevelSeal`, `veil`, inner meniscus groove, diagonal-corner `RimAlphaAtDir`), verified by `--probe-gpu-glass`.

---

### Task 1: Optical Tokens & Crisp Dual-Scale Backdrop (`Theme.cpp`, `DesktopBackdrop.cpp`)

**Files:**
- Modify: `src/ui/Theme.cpp`
- Modify: `src/ui/DesktopBackdrop.cpp`

**Interfaces:**
- Produces: `theme::GlassLook::ApplyStrength(float)` (`bandDip` 20–30, `peakDispDip` 13.5–21, `chroma` 0.042–0.098), `theme::FrostForBlur(float)` (`blurSigmaDip = 10.5*b*b`, `saturate = 1.00 + 0.18*b`), and `CropBlurBackdrop(...)` always populating `out->sharpBgra` whenever `radius >= 1`.

- [ ] **Step 1: Update `GlassLook::ApplyStrength` and `FrostForBlur` in `src/ui/Theme.cpp`**
  - Set `lens.bandDip = 20.0f + s * 10.0f`, `lens.peakDispDip = 13.5f + s * 7.5f`, `lens.chroma = 0.042f + s * 0.056f`.
  - Set `f.blurSigmaDip = 10.5f * b * b`, `f.saturate = 1.00f + 0.18f * b`, `f.brightness = 1.00f`.
- [ ] **Step 2: Refine `sharpSigmaDip` and fallback in `src/ui/DesktopBackdrop.cpp::CropBlurBackdrop`**
  - Use `sharpSigmaDip = std::clamp(sigmaClamped * 0.14f, 0.55f, 1.35f)`.
  - If `sharpRadius > 0 && sharpRadius < radius`, run `BlurBox3` with `sharpRadius`; otherwise whenever `radius >= 1`, copy `crop` directly into `out->sharpBgra` (applying `Saturate` if `saturate != 1.0f`) so 96 DPI half-res still delivers a crisp edge layer.

---

### Task 2: CPU & GPU Liquid Glass Optical Core (`GlassShader.cpp`, `GpuGlass.h`, `GpuGlass.cpp`)

**Files:**
- Modify: `src/ui/GlassShader.cpp`
- Modify: `src/ui/GpuGlass.h`
- Modify: `src/ui/GpuGlass.cpp`

**Interfaces:**
- Consumes: `Theme.cpp` optical tokens and `BackdropView::sharpBgra`.
- Produces: Upgraded `LensProfile`, `RimAlphaAtDir`, `ComposeGlass` (CPU), `ParamsFromLook`, and matching HLSL `PSMain` (GPU).

- [ ] **Step 1: Upgrade `LensProfile`, `RimAlphaAtDir`, and `ComposeGlass` in `src/ui/GlassShader.cpp`**
  - `LensProfile(t, falloff, edge)`: convex liquid meniscus profile using `corner4 = 4*nx^2*ny^2`, returning `0` at `t <= 0`, smooth shoulder + steep outer lip `pow(t, falloff*0.85f) * (1 + (1.15f + 1.65f*corner4)*(1-t)) + 0.28f*t*t*t*(1 + 0.45f*corner4)`.
  - Localized dispersion: `localChroma = chroma * (0.45f + 0.90f*edgeT*edgeT + 0.95f*corner4)` (0 when `chroma == 0`).
  - Dual-scale mix: `sharpMix = 0.86f * std::pow(edgeT, 1.35f)` (0 when `edgeT == 0`).
  - Clean interior veil: `veil = Clamp01(0.28f * tintA + 0.07f * reflection)`.
  - Meniscus inner thickness groove: crisp inner dark seam around `d ∈ [1.1, 3.6]` weighted by `back` and `corner4`, clamping `keep >= 0.72f`.
  - Corner Fresnel + caustic bounce: amplify `graze` and `focus` by `1 + 0.45f * corner4`.
  - `RimAlphaAtDir`: razor outer knife-edge + diagonal primary (`pow(ndl, 2.2)`) & counter-bounce (`pow(back, 2.6)`) concentrated at corners via `corner4`, tapering cleanly on unlit straight flanks.
  - Zero-ghosting bevel seal: when `hasBg`, `bevelSeal = Smoothstep(0.08f, 0.78f, edgeT) * 0.94f * Clamp01(a0 / 0.35f)`, `a = cov * (a0 + (1 - a0) * std::max(rimA, bevelSeal))`.
- [ ] **Step 2: Mirror all optical formulas in `src/ui/GpuGlass.h` and `src/ui/GpuGlass.cpp`**
  - Default `GpuGlassParams::lensSharpMix = 0.86f` in `GpuGlass.h` / `ParamsFromLook` (shader uses `pad1 = (useSharp_ && sharpSrv) ? clamp(p.lensSharpMix, 0, 1) : 0`).
  - Update HLSL `PSMain` in `src/ui/GpuGlass.cpp` to match CPU step-for-step (`LensProfile`, `localChroma`, `sharpMix`, `veil`, inner groove, Fresnel, `RimAlphaAtDir`, `bevelSeal`).

---

### Task 3: Fluid Micro-Dynamics & GPU Wire-Up (`HoverAndFeedback.cpp`, `PanelContainer.cpp`, `Presentation.cpp`)

**Files:**
- Modify: `src/ui/FolderWindow/HoverAndFeedback.cpp`
- Modify: `src/ui/Renderer/PanelContainer.cpp`
- Modify: `src/ui/FolderWindow/Presentation.cpp`

**Interfaces:**
- Consumes: `PlateSpec::lightShiftDeg` and `GpuGlassParams` sharp/light fields.
- Produces: Smooth `±22°` pointer rim light flow (`0.35°` quantization), bell-curve morph liquid tension (`sin(pi*morphT)`), and GPU submit wiring for `lightShiftDeg` + `sharpBackdrop`.

- [ ] **Step 1: Refine pointer light sweep in `src/ui/FolderWindow/HoverAndFeedback.cpp`**
  - Change `lightShiftTarget_ = std::clamp(nx * 18.0f - ny * 8.0f, -22.0f, 22.0f)` and lower wake delta threshold from `0.35f` to `0.15f`.
- [ ] **Step 2: Refine quantization & morph tension in `src/ui/Renderer/PanelContainer.cpp`**
  - Quantize `qLightShift` to `0.35f` steps (preserving exact `0.0f` when `fabs < 0.05f`).
  - In the morphing branch (`!atPanel`), compute `tension = sin(clamp(in.morphT, 0, 1) * pi)`; if `tension > 0.001f`, scale `spec.look.lens.peakDispDip *= (1.0f + 0.18f * tension)` and add `8.0f * tension` to `spec.lightShiftDeg`.
- [ ] **Step 3: Sync `lightShiftDeg` and sharp backdrop in `src/ui/FolderWindow/Presentation.cpp::RenderGpuGlassFrame`**
  - Assign `spec.lightShiftDeg = lightShiftDeg_` and wire `sharpBackdrop` / dimensions when available on the backdrop buffer.

---

### Task 4: Regression Probes, Dual Build & Visual Verification

**Files:**
- Modify: `src/probe/ProbeRender/Theme.cpp`
- Modify: `tools/recheck/run-gate.ps1` (if expected `test-render` count is pinned)

- [ ] **Step 1: Add 3 Liquid Glass fidelity assertions in `src/probe/ProbeRender/Theme.cpp::GlassControls`**
  - `液态玻璃消重影：glassOpacity=0.68 时边缘折射带高密封（A ≥ 225）且中心保半透`
  - `液态玻璃斜对角聚光：左上主角与右下反光角镜面均明显高于非迎光对角及直边中点`
  - `液态玻璃角部色散：高曲率圆角边带色散强于直边内侧`
- [ ] **Step 2: Update expected test count in `tools/recheck/run-gate.ps1` if pinned**
  - Align `test-render` expected count (+3 assertions).
- [ ] **Step 3: Build Release & slim and run verification gates**
  - Run `tools\build-b1.cmd Release` and `tools\build-b1.cmd slim` (verify 0 warnings).
  - Run `--test-render`, `--test-material`, `--test-widget`, `--probe-glass-snapshot`, `--probe-gpu-glass`, and `pwsh -NoProfile -File tools\recheck\check-build-modes.ps1`.
- [ ] **Step 4: Visually inspect rendered PNG outputs**
  - Inspect `--probe-gpu-glass` (`ios26-cpu.png`, `ios26-gpu.png`, `ios26-flat.png`) and `--test-render` (`B7a2C-parity-apple.png`) to confirm authentic Apple Liquid Glass appearance.
