# 第三方代码出处与合规记录 —— `third_party/liquid-glass/`

本目录内的代码**不是本项目（MacFolder）编写**，而是按用户要求「直接套用开源实现」收编的第三方库，
仅用于 **UI 设计样板**（`design/MacFolder-UI样板-v2.html`）演示液态玻璃效果。
**产品代码（`src/`）不依赖本目录**，见下方「产品端关系」。

---

## 1. 收编清单

| 项 | 值 |
|---|---|
| 包名 | `@avenra/liquid-glass` |
| 版本 | **1.2.0** |
| 作者 / 版权 | DevSam7t3 |
| 许可证 | **MIT**（全文见同目录 `LICENSE`，1066 字节） |
| 上游仓库 | https://github.com/DevSam7t3/liquid-glass |
| 文档 | https://docs.avenra.online/docs/liquid-glass/getting-started |
| npm 主页 | https://www.npmjs.com/package/@avenra/liquid-glass |
| 获取方式 | `https://registry.npmjs.org/@avenra/liquid-glass/-/liquid-glass-1.2.0.tgz`（`Invoke-WebRequest` 下载） |
| tarball SHA-256 | `9D99F35199FCBEE54589C37FC3662FF97BA6A510D30FFE10D67F34DFCFC8CA89` |
| 收编日期 | 2026-10-11 |

## 2. 收编文件与哈希（改动即视为供应链变更，须重新核对）

| 文件 | 大小 | SHA-256 |
|---|---|---|
| `liquid-glass.umd.min.js` | 44 274 B | `065C1FBDDB95FC31945F3D4A41D86D7590BC6470CB26BA19AD3B61A5D74DFBD8` |
| `liquid-glass.css` | 16 371 B | `BBD4F4AF5E93AFA4FD97E39C1505BA74CBB4F3F3B78835EEFEB77CCFE5DCB4D5` |
| `LICENSE` | 1 066 B | `90D8062A09F1CE07229374ECE66000DD1A8ED318F77E0A54F2934FEA21A61A1A` |

> 上游 `dist/` 里另有 `*.esm.js` / `*.cjs.js` / sourcemap / d.ts。本目录**只收编样板实际用到的两份产物 + 许可证**，不引入 sourcemap 与未使用的构建产物。

## 3. 合规判定（对 `MacFolder` 硬约束第 4 条）

项目硬约束：*「不复制 GPL / 无许可证项目的任何代码」*。逐条核对结果：

| 检查项 | 结果 |
|---|---|
| 许可证是否宽松、允许复制与再分发 | **是**，MIT |
| 是否要求本项目开源（copyleft） | **否**（MIT 无传染性） |
| 是否保留版权声明与许可证全文 | **是**，`LICENSE` 原样随附 |
| 是否可商用 / 修改 / 再分发 | **可以** |
| 唯一义务 | 再分发时保留版权声明与许可全文 —— 本目录的 `LICENSE` + 本文件即满足 |

**结论：符合项目硬约束，可收编。**

## 4. 产品端关系（重要，别误读）

> **本目录只服务于「设计样板」。产品（Win32 + Direct2D，`src/`）保持零依赖。**

原因与替代路径（详见 [`docs/液态玻璃原生落地路径备忘-v1.md`](../../docs/液态玻璃原生落地路径备忘-v1.md)）：

- 该库的实现手段是 Chromium 专属的 `backdrop-filter: url(#svgfilter)`（源码里 `supportsBackdropFilter()` 会检测 `window.chrome`）。
  **原生 Win32 窗口没有 `backdrop-filter`**，因此这份 JS **不能**被产品端调用。
- 但它用到的**效果链**在 Direct2D 里有内建对应物，可 1:1 复刻：

  | 该库（SVG） | 产品端（Direct2D） |
  |---|---|
  | `feImage`（位移图 / 高光图） | `ID2D1Bitmap`（CPU 生成 DIB，或 compute shader） |
  | `feGaussianBlur` | `CLSID_D2D1GaussianBlur` |
  | `feDisplacementMap` | `CLSID_D2D1DisplacementMap`（`SCALE` / `X_CHANNEL_SELECT` / `Y_CHANNEL_SELECT`） |
  | `feColorMatrix type="saturate"` | `CLSID_D2D1Saturation` 或 `CLSID_D2D1ColorMatrix` |
  | `feComposite` / `feBlend`（镜面高光叠加） | `CLSID_D2D1Composite` / `CLSID_D2D1Blend` |
  | `Spring`（弹性动效） | 自写弹簧积分器（原本就是纯数学） |
  | `backdrop-filter` 的「采样身后像素」 | **DXGI 桌面复制**（`IDXGIOutputDuplication`）+ 区域拷贝 |

- 其位移图算法是**纯 CPU 数学**（`compute1D` Snell 定律 128 采样 → `compute2D` 绕圆角矩形铺开 → `computeSpecular` 边缘镜面光 → `imageDataToURL`），
  无 GPU 依赖，可原样移植为 C++。**这是本库相对其他候选（React/WebGL/WebGPU 系）的关键优势。**

## 5. 升级 / 移除指引

- **升级**：重新下载对应版本 tarball，核对 tarball 与文件哈希后改写本文表格；**不得只替换文件而不改本记录**。
- **移除**：删除本目录即可，样板将失去折射（会退化为 CSS 模糊降级），产品不受影响。
