# 第三方代码出处与合规记录 —— `third_party/liquid-gl/`

本目录只记录**算法来源与许可证**；产品端按数学**重写为 C++**，不直接执行 JS/WebGL。

| 项 | 值 |
|---|---|
| 包名 | `liquid-gl` |
| 版本 | **3.0.0** |
| 作者 / 版权 | **NaughtyDuk** |
| 许可证 | **MIT**（全文见同目录 `LICENSE`，1730 B，SHA-256 `B0A6DD5A8ECB67E51FAA7C4F66988BE318A53DFCC024CCDAD0A261707B2F65AA`） |
| 上游 | npm：`https://www.npmjs.com/package/liquid-gl`（仓库 URL 未在 package.json 中给出） |
| 获取 | `https://unpkg.com/liquid-gl@3.0.0/liquidGL.js`（297 144 B，SHA-256 `85FC1DD0A57877908D5BE0CE628AAC09AB56494EB1E75829B09B270884627E27`） |
| 采样日期 | 2026-10-22 |

> 本目录**未复制 bundle**，只按 GLSL 数学重写；下载件哈希用于复核同一版本。

## 产品端用了什么

`liquidGL.js` 的片元着色器（`fsSource`，bundle 第 2965–3161 行）定义了一套比 Avenra 更接近 Apple 的材质模型：

| 着色器量 | 数学 | 产品端 C++ |
|---|---|---|
| `udRoundBox` | 圆角矩形 SDF | `RoundedRectSdf` |
| `edgeFactor` | `1 - smoothstep(0, bevelWidth·minDim, insideDist)` | **宽折射带**（整个 bevel 内都有位移） |
| `offsetAmt` | `edge·refraction + edge^10·bevelDepth` | 平滑主体 + 锐利边缘 |
| `cornerNormal` | SDF 梯度（默认向内采样） | 同 |
| `centreBlend` | `smoothstep(0.15,0.45, len(p/minDim))` | 中心不折射 |
| `magnify` | `localUV=(uv-0.5)/magnify+0.5` | 预留（本轮 1.0） |
| `chroma` | `offset·aberration`，R/B 反向 | `ApplyRefraction` 的 ±chroma |
| `specular` | 两个移动光斑的加法高光 | **未采用**（Apple 控制中心是静态光；改用 Renderer 的方向性边光） |

- 默认参数（bundle 第 8715–8718 行）：`refraction=0.01`、`bevelDepth=0.08`、`bevelWidth=0.15`、`aberration=0`、`frost=0`、`magnify=1`。
- 产品端把这些**归一化量**乘 `min(panelW, panelH)` 换成像素；见 `src/ui/Material.cpp::BuildGlassFieldSmooth`。
- 许可证：MIT，允许复制/修改/再分发；本目录保留 LICENSE 全文。若将来复制代码，本表补文件哈希。
