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

> 上游路径为 npm tarball 内实际路径（2026-10-11 子审计下载 `9D99F351…` 逐字节核对，与本表哈希一致）。

| 文件 | 大小 | SHA-256 | 上游路径（tarball 内） |
|---|---|---|---|
| `liquid-glass.umd.min.js` | 44 274 B | `065C1FBDDB95FC31945F3D4A41D86D7590BC6470CB26BA19AD3B61A5D74DFBD8` | `dist/liquid-glass.umd.min.js` |
| `liquid-glass.css` | 16 371 B | `BBD4F4AF5E93AFA4FD97E39C1505BA74CBB4F3F3B78835EEFEB77CCFE5DCB4D5` | `package/styles/liquid-glass.css`（**不在 `dist/`**） |
| `LICENSE` | 1 066 B | `90D8062A09F1CE07229374ECE66000DD1A8ED318F77E0A54F2934FEA21A61A1A` | `LICENSE` |

> vendored 两份产物自身无版本 / 包名 / banner 注释，版本声明以 §1 记录为准；需要复核时重新下载 §1 的 tarball 核对哈希与上述路径。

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

## 5. 样板引用方式：**不要**给这两份文件加 SRI（`integrity`）

**结论：本目录的 JS/CSS 在样板里必须用普通 `<script src>` / `<link rel="stylesheet">` 引用，不得添加 `integrity` 属性。**

**原因（实测，2026-10-11）**：Chromium **会拦截 `file://` 下带 SRI 的子资源** —— file:// 的响应属于 opaque origin，完整性校验无法完成，于是整个资源不加载。

受控实验（同一份样板，唯一差别是去掉 `integrity`）：

| 版本 | `typeof LiquidGlass` | `window.__MF.backend` | 库 CSS 是否生效（`.lg-clone{contain:strict}`） | `document.styleSheets.length` |
|---|---|---|---|---|
| 带 `integrity`（哈希声明**完全正确**） | `undefined` | `library-missing` | 否（`contain:none`） | 1 |
| 去掉 `integrity`（其余完全相同） | `object` | `svg-refraction` | 是（`contain:strict`） | 2 |

> 声明的哈希本身没有写错：实测 `liquid-glass.umd.min.js` = `BlwfvduV/DGUXz1KQdhtdZC8ZHDLJroZrTthpddN+9g=`、`liquid-glass.css` = `u9T0r16Tr6T9l+OcFQW6dMu08/O3iDXu/rd8z+XctNU=`，与文件逐字节相符。
> 失效纯粹来自 `file://` + SRI 的组合，与文件内容无关。

**后果（当天真实发生过）**：加上 SRI 后，样板从磁盘直接打开时**完全没有液态玻璃**（只有 CSS 模糊降级），`design/selftest-v2.ps1` 出现 5/8 失败（`backend=library-missing`），且已交付的 11 张效果图**无法再从源码复现**。移除 SRI 后自检恢复 8/8 + 点击 3/3 全绿、退出码 0，重出图与交付图一致（**除右下 24×9 px 时钟区外逐像素一致**，KI-013 口径；`?clock=` 已可冻结时钟）。

**供应链完整性由什么保证**：本文 §1–§2 的 tarball 与文件 SHA-256 记录（升级时逐项核对），而不是 SRI。
**如果将来改为经 HTTP 提供样板**：可以按 §2 的哈希补回 `integrity`（HTTP 响应不透明性问题消失），此时 SRI 才是有效控制。

## 6. 升级 / 移除指引

- **升级**：重新下载对应版本 tarball，核对 tarball 与文件哈希后改写本文表格；**不得只替换文件而不改本记录**。
- **移除**：删除本目录即可，样板将失去折射（会退化为 CSS 模糊降级），产品不受影响。

---

## 7. 产品端算法移植（D61 · 2026-10-22）

> **D61 已取消"产品端零依赖"**（用户明确指令，见 `docs/decisions-v3.md` D61）。
> 但产品端仍**不加载**本目录的 JS/CSS —— 它们依赖 Chromium 的 `backdrop-filter`，Win32 原生窗口没有。
> 实际采用的方式是**按数学重写**：

| 产品文件 | 来源（MIT） | 用到的内容 | 是否复制代码 |
|---|---|---|---|
| `src/ui/Material.{h,cpp}` | `@avenra/liquid-glass` 1.2.0（© DevSam7t3） | `compute1D` 的 Snell 公式、`convexSquircle` 剖面、`compute2D` 的圆角矩形铺开（改用等价 SDF） | **否**，C++ 重写；文件头已标来源 |
| `src/ui/Material.cpp` | `liquid-glass-js` 0.1.0（© 2026 Eamon Liu） | R/G/B 三通道不同位移比例（色散） | **否**，C++ 重写；文件头已标来源 |

- 两库均为 **MIT**，允许复制/修改/再分发；本项目选择"重写 + 标注"以保持代码风格与可测试性。
- 样例与许可证哈希（2026-10-22 从 unpkg 取样）：
  · `liquid-glass-js@0.1.0/src/liquid-glass.js` SHA-256
    `0B88AD3B616A927440B3110DE8D24EE4BF9634F789143112EF36A520AD086A42`（20 764 B）
  · `LICENSE-liquid-glass-js` SHA-256
    `38F43D9A61EE72EF0A43601AE7957592A9C9A0238B470D26FE9F1DC333EC5EDE`（1 066 B）
  · Avenra 的许可证与产物哈希见本文 §1–§2。
- **若未来改为直接 vendoring C/C++ 代码**：仍须在本表补"来源 + 版本 + 许可证 + 文件哈希"。
