# MacFolder —— Windows 桌面「程序文件夹」（macOS 风格）

把一个「程序文件夹」放到 Windows 桌面上：常态是一个文件夹图标（像原生桌面图标一样**沉在窗口之下**），
**单击展开**成圆角网格，网格里**单击即启动**；支持**拖入 / 拖出 / 拖动排序**，位置与内容重启后保持不变。

> **当前状态：设计已定稿（R6 · 设计审查轮完成）。设计升到 v4、UI 升到 v3、流程升到 v4（R0–R6 + B0–B8）；
> [decisions.md](docs/decisions.md) 的 D1–D20 全部有结论，[功能增量建议-v2](docs/MacFolder-功能增量建议-v2.md) 的 F1–F20 已逐条定论（采纳 7 / 缓议 13）；
> 功能设计审查的 FD-01…FD-25 + 6 项 P3 已全部落文档；**R6 只读审查的 10 项发现中 4 项已修（KI-034/035/036/037）、6 项随 B 批落地（KI-038…043）**；
> 门禁工具已落地并实测（回归全绿 + 门禁 0 = PROOF PASS + **新增 env-check 门禁 0 夹具**）；
> **尚未编写任何产品源代码**。**

| 项 | 值 |
|---|---|
| 项目根目录 | `C:\Users\19155\Desktop\MacFolder`（**刻意使用 ASCII 路径**：CMake/MSVC 对非 ASCII 路径易踩编码坑） |
| 选定路线 | 全新自研（不复制 GPL / 无许可证项目代码） |
| 技术栈 | C++20 / Win32 + Direct2D + DirectWrite + WIC |
| 构建 | CMake + Ninja（VS 18 自带，**零新装**） |
| 交付形态 | 免安装单文件 `MacFolder.exe`（可选安装器） |
| 许可证 | **MIT**（根 [LICENSE](LICENSE) 已提交，全文完整；权利主体沿用 `MacFolder <macfolder@local>`，见 [KI-022](docs/known-issues.md)；第三方库 MIT 见 `third_party/liquid-glass/LICENSE`） |
| 下一步 | **B1 · 工程骨架 + 四支探针**（等你确认后开工） |

## 设计文档

- [Windows桌面程序文件夹-设计-v4.md](docs/Windows桌面程序文件夹-设计-v4.md) —— **技术设计（当前，已定稿）**：目标/非目标、
  **验收标准 A1–A23**（生效编号 A1–A15 + A18）、交互与视觉规格（**含修饰键矩阵 / 拖入处置 / 翻页交互 / 边缘避让矩阵 / 右键菜单清单冻结**）、
  架构与模块设计、**ConfigStore schema 2（每显示器 `positions` 映射 + 全局 `settings` 全字段表）**、
  **桌面层 Z 序三级方案（本项目最大技术风险）**、构建布局、里程碑 M1–M5、风险与对策、开源项目调研与合规红线、
  **附录 C.2 产品端 C++ 编码红线**。
  **取代 v3（保留可回溯）；本版落地 R6 设计审查的 settings schema 补全（KI-038）等 5 项。**
- [MacFolder-UI样式与交互-v3.md](docs/MacFolder-UI样式与交互-v3.md) —— **UI 设计规格（当前，已定稿）**：v1→v2 变更对照、
  液态玻璃物理参数表、三条硬规则（禁止玻璃叠玻璃 / 玻璃体必须半透明 / 背景必须有结构）、
  **设置面板三组（外观/行为/数据）+ 定位 clamp**、**条目菜单与状态反馈样式（§11）**、搜索框规格、
  开源依赖与合规、样板复现与 URL 参数表、观感取舍（**已全部闭合**）。
- [液态玻璃原生落地路径备忘-v1.md](docs/液态玻璃原生落地路径备忘-v1.md) —— **产品端怎么做出这个效果**：
  SVG/Chromium 效果链 → Direct2D 内建效果的一一映射、DXGI 桌面复制抓帧、三条路线（纯原生 / WebView2 混合 / 不可能路线）
  的代价与风险、对 M4 与 B7 批次的影响。**结论：网页实现无法原样进产品，能落地的是效果链。**
- [MacFolder-工作流程与批次计划-v4.md](docs/MacFolder-工作流程与批次计划-v4.md) —— **当前施工流程（取代 v3）**：
  门禁 0（夹具必须可被反证）、五条门禁、证据唯一命名与可复现判据、**R0–R5 整改轮** + B0–B8 施工批、
  **A1–A15 + A18 验收矩阵（含作废编号留档）**、4 个参与点、状态词表与缺陷回流；
  **时间盒唯一真源 = R5 1.5–2.5h + B 轮 40–63h ≈ 41.5–65.5h**。
- [MacFolder-功能增量建议-v2.md](docs/MacFolder-功能增量建议-v2.md) —— **功能增量（F1–F20，已定论）**：
  **采纳 7 项**（F1 热键 / F2+F3 条目菜单+失效清理 / F6 撤销 / F15 边缘避让 / F7+F8 状态反馈）；
  **缓议 13 项**（规格已全部写入设计-v4 / UI-v3，采纳时只需改时间盒）。
- [decisions.md](docs/decisions.md) —— **B0 决策表（D1–D20，已全部定稿）**：每项含定稿结论、备选代价（留档）与影响批次。**无"待定"项。**
- [known-issues.md](docs/known-issues.md) —— **缺陷登记**：KI-001…KI-043，含状态更新规则；
  **§7 为 R5 新增**（KI-031 无障碍悬空 / KI-032 schema 迁移未实现 / KI-033 UWP 指示点不做）；
  **§8 为 R6 新增**（KI-034…KI-043：KI-034 永绿门禁 / KI-035 空格路径 / KI-036 gitignore / KI-037 未排期审查 / KI-038…043 契约缺口）。
- [设计方案审查-R6-v1.md](docs/设计方案审查-R6-v1.md) —— **R6 只读审查报告**：10 项发现（P1×1 / P2×6 / P3×3）+ 按批落地实施计划 + 实测原始输出。
- [MacFolder-优化清单-v2.md](docs/MacFolder-优化清单-v2.md) —— **一处看全**：已完成 **32 项** / 待办 **8 项**（B 批，B0 已完成）/
  决策已全部定稿（D1–D20），外加文件清单（R5 新增 5 升版文档 + 7 处改动）。

## UI 样板（可交互 + 效果图）

**v2 · 液态玻璃（当前）**

- **可交互样板**：[design/MacFolder-UI样板-v2.html](design/MacFolder-UI样板-v2.html) —— 浏览器打开即可玩（需与 `third_party/` 同目录结构）：
  展开/收起、翻页、右键菜单、拖拽排序、主题与网格切换、设置面板、开源玻璃控件、材质对照、规格标注。
- **效果图**（11 张 1440×900 PNG，位于 `design/`）：收起态、展开态、浅色 4×4、规格标注、空态、窗口覆盖（z 序）、
  目标丢失、向右展开、**设置面板**、**开源玻璃控件**、**材质对照（传统毛玻璃 vs 液态玻璃）**。
- **渲染脚本**：[design/render-v2.ps1](design/render-v2.ps1)（Edge 无头渲染，可随时重出图）。
- **自检脚本**：[design/selftest-v2.ps1](design/selftest-v2.ps1)（读回样板自报的运行态，断言主题/玻璃/尺寸/负向参数/滑块读数，
  并跑点击回归用例 —— 曾有一处"点图标展开失效"的缺陷靠它才被钉住；**R5 新增第 4 条用例：收起态图标右键应弹出同源菜单（FD-17）**，
  该用例已用"先跑红、再跑绿"证明它不是永远绿的夹具；过渡动画为观察项，需 `--screenshot` 下人工/截图核验）。
- **第三方库**：[third_party/liquid-glass/](third_party/liquid-glass/PROVENANCE.md) —— `@avenra/liquid-glass` v1.2.0（MIT），
  出处 / 版本 / tarball 与文件哈希 / 合规判定全部记录在 PROVENANCE.md。**只在样板中使用，产品端零依赖。**

**v1（已于 2026-10-11 按你的指示删除）**

- 旧的传统毛玻璃样板（`MacFolder-UI样板-v1.html`）与其 8 张 `-v1-0N-*.png`、v1 专用渲染脚本 `design/render.ps1` 已删除。
  其"点图标展开失效"缺陷的修补只改事件处理、视觉与尺寸零改动（分析见 [UI 规格 v3](docs/MacFolder-UI样式与交互-v3.md) §1.2）。
  如需回溯：`git show v0.1-design-baseline:design/MacFolder-UI样板-v1.html`。

## 环境（本机实测，2026-10-11）

| 组件 | 路径 / 版本 |
|---|---|
| 编译器 | `C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231\bin\Hostx64\x64\cl.exe`（cl 19.51.36257） |
| 环境脚本 | `...\VC\Auxiliary\Build\vcvars64.bat` |
| CMake | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`（4.3.1-msvc1） |
| Ninja | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe` |
| MSBuild | `...\MSBuild\Current\Bin\MSBuild.exe`（18.10.1） |
| Windows SDK | `C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0`（含 `d2d1_3.h` / `dwrite_3.h` / `wincodec.h`） |
| 不存在 | .NET SDK（`dotnet --list-sdks` = 0）、Rust/cargo —— 故不使用相关路线 |

## 目录结构

```
MacFolder/
├─ README.md                 本文件
├─ LICENSE                  MIT 许可证全文
├─ .gitattributes            换行与二进制属性锁定（含 third_party/** eol=lf）
├─ .gitignore
├─ docs/
│  ├─ Windows桌面程序文件夹-设计-v4.md（**当前**）+ `-v3.md`（保留可回溯；v2/v1 已删）
│  ├─ MacFolder-UI样式与交互-v3.md（**当前**）+ `-v2.md`（保留可回溯）
│  ├─ MacFolder-工作流程与批次计划-v4.md（**当前**）+ `-v3.md` / `-v2.md`（保留可回溯）
│  ├─ MacFolder-功能增量建议-v2.md（**当前**，F1–F20 已定论）+ `-v1.md`（保留）
│  ├─ 液态玻璃原生落地路径备忘-v1.md
│  ├─ 设计方案审查-R6-v1.md      R6 只读审查报告（10 项发现 + 落地计划）
│  ├─ decisions.md           B0 决策表（**D1–D20 已定稿**）
│  ├─ known-issues.md        缺陷登记（KI-001…KI-043；§7=R5、§8=R6）
│  ├─ MacFolder-优化清单-v2.md  优化清单（已完成 32 / 待办 8 / 决策已定稿）
│  └─ evidence/              批次证据（探针日志、截图、门禁输出）
├─ design/                   UI 样板 v2（液态玻璃）：HTML + 11 张图 + render-v2 / selftest-v2（v1 已删）
├─ src/
│  ├─ app/                   启动、单实例、命令行、托盘
│  ├─ config/                ConfigStore、原子写
│  ├─ shell/                 IconService、ShortcutService、LaunchService、ShellObserver
│  ├─ ui/                    FolderWindow、Renderer、LayoutEngine、Animator、InputRouter、DropTarget、Theme
│  └─ common/                Dpi、Log、Strings、Json
├─ tools/                    env-check / regression / prove-gate-can-fail / prove-env-check-can-fail（已落地）；
│                            M1 四支探针与 bench.ps1 分别由 B1 / B4 产出
├─ assets/                   图标、字符串表
└─ third_party/
   └─ liquid-glass/          设计样板用的开源实现（MIT，含 PROVENANCE.md）；产品端不依赖
```

## 构建（代码就绪后）

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## 里程碑

| # | 内容 | 状态 |
|---|---|---|
| M1 | 四支探针（desktop-layer / duplication / dwm-backdrop / glass-chain）+ 钉底窗口 + 托盘 + 单实例 | 未开始（**设计已定稿，等你说开工**） |
| M2 | 图标提取与缓存、快捷方式解析、单击启动 | 未开始 |
| M3 | 展开/收起、网格布局、拖放、排序、持久化 | 未开始 |
| M4 | Mac 观感：液态玻璃（折射位移 + 镜面边缘光）、阴影、弹簧动画、分页圆点、深浅色 | 未开始（**需先读[液态玻璃原生落地路径备忘-v1.md](docs/液态玻璃原生落地路径备忘-v1.md)**：v1 规格里的「产品可选 DWM backdrop」在桌面层挂件上不成立，须走桌面抓帧 + Direct2D 效果链） |
| M5 | 多文件夹管理、自启开关、崩溃恢复、打包与验收 | 未开始 |

> **F 项归位（v4 定稿）**：[功能增量建议 F1–F20](docs/MacFolder-功能增量建议-v2.md) 已定论 ——
> **采纳 7 项**折进里程碑：F1 → M5（B6）、F2+F3+F6 → M3（B5）、F15 → M3（B4）、F7+F8 → M4（B7b）；
> **缓议 13 项**不进本版时间盒（F19/F20 → M1 只留共存进程记录，F17 → M3，F10–F13 → M5，F14 → M4，F9/F16/F18 → M4）。
> 验收**生效编号 = A1–A15 + A18**；A16/A17/A19/A20/A21/A22/A23 随缓议作废（原文在批次计划-v4 E 表留档可查）。
> **总量 = R5 1.5–2.5h + B 轮 40–63h ≈ 41.5–65.5h**（唯一真源：[批次计划-v4 B.1](docs/MacFolder-工作流程与批次计划-v4.md)）。

## 硬约束（编码阶段必须遵守）

1. **不注入**真实鼠标/键盘输入到桌面或他人窗口（不用 `SendInput` / `mouse_event` / `SetCursorPos`，不使用全局钩子）；
2. 不 `SetWindowPos` 他人窗口、不 hook 其他进程；
3. 未经用户同意不写自启动项、不改系统设置；
4. 不复制 GPL / 无许可证项目的任何代码（详见设计文档附录 A 与 C）。

## 决策与下一步

**决策已全部定稿**（[decisions.md](docs/decisions.md)，**D1–D20 无"待定"项**，2026-10-11 按推荐默认闭合）：

| 组 | 内容 | 状态 |
|---|---|---|
| **D1–D8** | 展开方向 · 网格容量 · 镜像模式 · 开机自启 · 显示名称 · 设置界面复杂度 · 每文件夹独立外观 · 数据目录 | ✅ 已定稿 |
| **D9–D13** | 圆角/时长取代（**已追认**）· B7 拆分与预算 · 三支探针进 B1 · 证据命名 · 材质口径 | ✅ 已定稿 |
| **D14–D19** | 便携模式 · 全局热键键位 · 条目菜单范围 · 撤销作用域 · 搜索过滤 · 运行中指示口径 | ✅ 已定稿 |
| **D20** | 启动后是否收起（**默认不收起**，FD-08 抽出） | ✅ 已定稿 |

**F 项结论**（[功能增量建议-v2](docs/MacFolder-功能增量建议-v2.md)）：**采纳 7 项**（F1 / F2+F3 / F6 / F15 / F7+F8）· **缓议 13 项**。

**下一步 = B1 · 工程骨架 + 四支探针**（4–7h）：CMake C++20 `/W4` UNICODE · `--probe-desktop-layer` / `--probe-duplication` /
`--probe-dwm-backdrop` / `--probe-glass-chain` · 钉底窗口 + 位置最小配置 · 托盘 + 单实例 → **拍板 L1/L2/L3 与材质路线**。
**开工需你一句话确认。**
