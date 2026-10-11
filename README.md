# MacFolder —— Windows 桌面「程序文件夹」（macOS 风格）

把一个「程序文件夹」放到 Windows 桌面上：常态是一个文件夹图标（像原生桌面图标一样**沉在窗口之下**），
**单击展开**成圆角网格，网格里**单击即启动**；支持**拖入 / 拖出 / 拖动排序**，位置与内容重启后保持不变。

> **当前状态：设计阶段 + 流程整改（R 轮）。设计文档已升到 v2（v1 已删除）；UI 已按「液态玻璃（Liquid Glass）」重设计为 v2 并产出样板；
> 流程已升到 [批次计划 v3](docs/MacFolder-工作流程与批次计划-v3.md)（R0–R4 整改轮 + B0–B8，并入 [功能增量建议 F1–F20](docs/MacFolder-功能增量建议-v1.md)，总量重估 54–84h），门禁工具已落地并实测；
> **尚未编写任何产品源代码**。**

| 项 | 值 |
|---|---|
| 项目根目录 | `C:\Users\19155\Desktop\MacFolder`（**刻意使用 ASCII 路径**：CMake/MSVC 对非 ASCII 路径易踩编码坑） |
| 选定路线 | 全新自研（不复制 GPL / 无许可证项目代码） |
| 技术栈 | C++20 / Win32 + Direct2D + DirectWrite + WIC |
| 构建 | CMake + Ninja（VS 18 自带，**零新装**） |
| 交付形态 | 免安装单文件 `MacFolder.exe`（可选安装器） |
| 许可证 | **MIT**（根 [LICENSE](LICENSE) 已提交，全文完整；第三方库 MIT 见 `third_party/liquid-glass/LICENSE`） |

## 设计文档

- [Windows桌面程序文件夹-设计-v2.md](docs/Windows桌面程序文件夹-设计-v2.md) —— **技术设计（当前）**：目标/非目标、**12 条验收标准 A1–A12**、
  交互与视觉规格、架构与模块设计、**桌面层 Z 序三级方案（本项目最大技术风险）**、构建布局、里程碑 M1–M5、
  风险与对策、开源项目调研与合规红线。**取代已删除的 v1，并内联全部已知更正（见该文件头 6 条）。**
- [MacFolder-UI样式与交互-v2.md](docs/MacFolder-UI样式与交互-v2.md) —— **UI 设计规格 v2（液态玻璃）**：v1→v2 变更对照、
  液态玻璃物理参数表、三条硬规则（禁止玻璃叠玻璃 / 玻璃体必须半透明 / 背景必须有结构）、玻璃控件与设置面板规格、
  开源依赖与合规、样板复现与 URL 参数表、10 项观感取舍。
- [液态玻璃原生落地路径备忘-v1.md](docs/液态玻璃原生落地路径备忘-v1.md) —— **产品端怎么做出这个效果**：
  SVG/Chromium 效果链 → Direct2D 内建效果的一一映射、DXGI 桌面复制抓帧、三条路线（纯原生 / WebView2 混合 / 不可能路线）
  的代价与风险、对 M4 与 B7 批次的影响。**结论：网页实现无法原样进产品，能落地的是效果链。**
- [MacFolder-工作流程与批次计划-v3.md](docs/MacFolder-工作流程与批次计划-v3.md) —— **当前施工流程（取代 v2）**：
  门禁 0（夹具必须可被反证）、五条门禁、证据唯一命名与可复现判据、R0–R4 整改轮 + B0–B8 施工批（B2/B3 已合并为 B2′）、
  A1–A12 验收矩阵、4 个参与点、状态词表与缺陷回流；**v3 在 v2 基础上并入功能增量 F1–F20（批范围 / 验收 A13–A20 / 时间盒）**。
- [MacFolder-功能增量建议-v1.md](docs/MacFolder-功能增量建议-v1.md) —— **功能缺口提案（F1–F20，全部待拍板）**：
  交互与输入（全局热键 / 条目级右键菜单 / 多选批量 / 跨页拖动 / 撤销）、状态与反馈（运行中指示点 / 启动反馈 / 收起态名称）、
  创建与数据（一键导入 / 导出导入 / 便携模式）、外观与自适应（跟随壁纸取色 / 边缘避让 / 搜索过滤 / 无障碍）、弹性与兼容（Z 序降级开关 / 共存检测），
  附与现有文档的冲突清单、新增决策 D14–D19 与采纳勾选表。
- [decisions.md](docs/decisions.md) —— **B0 决策表**：原设计 8 问 + 新增 5 项（D1–D13），每项含推荐默认、备选代价与影响批次。
- [known-issues.md](docs/known-issues.md) —— **缺陷登记**：审查 v2 的 P0×2 / P1×9 / P2 与环境遗留，逐条指派 R1–R4，含状态更新规则。
- [MacFolder-优化清单-v1.md](docs/MacFolder-优化清单-v1.md) —— **一处看全**：已完成 27 项优化（R0 15 + R 轮 12）/ 待办 9 项（B 批）/ 待你拍板 13 项（D9 已采纳待追认），
  外加本次优化涉及的文件清单（新增 10 / 修改 5 / 删除 11 / 迁移 1）。

## UI 样板（可交互 + 效果图）

**v2 · 液态玻璃（当前）**

- **可交互样板**：[design/MacFolder-UI样板-v2.html](design/MacFolder-UI样板-v2.html) —— 浏览器打开即可玩（需与 `third_party/` 同目录结构）：
  展开/收起、翻页、右键菜单、拖拽排序、主题与网格切换、设置面板、开源玻璃控件、材质对照、规格标注。
- **效果图**（11 张 1440×900 PNG，位于 `design/`）：收起态、展开态、浅色 4×4、规格标注、空态、窗口覆盖（z 序）、
  目标丢失、向右展开、**设置面板**、**开源玻璃控件**、**材质对照（传统毛玻璃 vs 液态玻璃）**。
- **渲染脚本**：[design/render-v2.ps1](design/render-v2.ps1)（Edge 无头渲染，可随时重出图）。
- **自检脚本**：[design/selftest-v2.ps1](design/selftest-v2.ps1)（读回样板自报的运行态，断言主题/玻璃/尺寸/负向参数/滑块读数，
  并跑点击回归用例 —— 曾有一处"点图标展开失效"的缺陷靠它才被钉住；过渡动画为观察项，需 `--screenshot` 下人工/截图核验）。
- **第三方库**：[third_party/liquid-glass/](third_party/liquid-glass/PROVENANCE.md) —— `@avenra/liquid-glass` v1.2.0（MIT），
  出处 / 版本 / tarball 与文件哈希 / 合规判定全部记录在 PROVENANCE.md。**只在样板中使用，产品端零依赖。**

**v1（已于 2026-10-11 按你的指示删除）**

- 旧的传统毛玻璃样板（`MacFolder-UI样板-v1.html`）与其 8 张 `-v1-0N-*.png`、v1 专用渲染脚本 `design/render.ps1` 已删除。
  其"点图标展开失效"缺陷的修补只改事件处理、视觉与尺寸零改动（分析见 [UI 规格 v2](docs/MacFolder-UI样式与交互-v2.md) §1.2）。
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
│  ├─ Windows桌面程序文件夹-设计-v2.md（**当前**）
│  ├─ MacFolder-UI样式与交互-v2.md（**当前**）
│  ├─ MacFolder-工作流程与批次计划-v3.md（**当前**）+ `-v2.md`（保留可回溯）
│  ├─ MacFolder-功能增量建议-v1.md（**F1–F20 待拍板**）
│  ├─ 液态玻璃原生落地路径备忘-v1.md
│  ├─ decisions.md           B0 决策表（D1–D13，待拍板）
│  ├─ known-issues.md        缺陷登记（KI-001…）
│  ├─ MacFolder-优化清单-v1.md  优化清单（已完成 / 待办 / 待拍板）
│  └─ evidence/              批次证据（探针日志、截图、门禁输出）
├─ design/                   UI 样板 v2（液态玻璃）：HTML + 11 张图 + render-v2 / selftest-v2（v1 已删）
├─ src/
│  ├─ app/                   启动、单实例、命令行、托盘
│  ├─ config/                ConfigStore、原子写
│  ├─ shell/                 IconService、ShortcutService、LaunchService、ShellObserver
│  ├─ ui/                    FolderWindow、Renderer、LayoutEngine、Animator、InputRouter、DropTarget、Theme
│  └─ common/                Dpi、Log、Strings、Json
├─ tools/                    env-check.ps1 / regression.ps1 / prove-gate-can-fail.ps1（已落地）；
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
| M1 | 四支探针（desktop-layer / duplication / dwm-backdrop / glass-chain）+ 钉底窗口 + 托盘 + 单实例 | 未开始（**等设计确认**） |
| M2 | 图标提取与缓存、快捷方式解析、单击启动 | 未开始 |
| M3 | 展开/收起、网格布局、拖放、排序、持久化 | 未开始 |
| M4 | Mac 观感：液态玻璃（折射位移 + 镜面边缘光）、阴影、弹簧动画、分页圆点、深浅色 | 未开始（**需先读[液态玻璃原生落地路径备忘-v1.md](docs/液态玻璃原生落地路径备忘-v1.md)**：v1 规格里的「产品可选 DWM backdrop」在桌面层挂件上不成立，须走桌面抓帧 + Direct2D 效果链） |
| M5 | 多文件夹管理、自启开关、崩溃恢复、打包与验收 A1–A12 | 未开始 |

> **v3 增量归位**：[功能增量建议 F1–F20](docs/MacFolder-功能增量建议-v1.md) 已折进里程碑 —— F19/F20 → M1，F15/F17 → M3，F2–F6 → M3，F1/F10–F13 → M5，F14 → M4，F7–F9/F16/F18 → M4；验收新增 A13–A20（仅对应 F 采纳后生效）。

## 硬约束（编码阶段必须遵守）

1. **不注入**真实鼠标/键盘输入到桌面或他人窗口（不用 `SendInput` / `mouse_event` / `SetCursorPos`，不使用全局钩子）；
2. 不 `SetWindowPos` 他人窗口、不 hook 其他进程；
3. 未经用户同意不写自启动项、不改系统设置；
4. 不复制 GPL / 无许可证项目的任何代码（详见设计文档附录 A 与 C）。

## 待确认（[decisions.md](docs/decisions.md)）

展开方向、网格容量、镜像模式、开机自启、是否显示名称、设置界面复杂度、每文件夹独立外观、数据目录位置（**D1–D8**），
另新增 4 项：B7 拆分与预算、`--probe-duplication` 进 B1、证据命名统一、材质口径（**D10–D13**），
再由**功能增量**带来 6 项：便携模式、全局热键键位、条目菜单范围、撤销作用域、搜索过滤、运行中指示口径（**D14–D19**）。
**D9 已采纳**（圆角 24/30、展开 300ms、悬停 90ms，与设计-v2 一致，待你追认）。
另需逐条拍板 [功能增量建议 F1–F20](docs/MacFolder-功能增量建议-v1.md)（可整体砍）。
**不允许"待定"进入 B1。**
