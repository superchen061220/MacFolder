# MacFolder —— Windows 桌面「程序文件夹」（macOS 风格）

把一个「程序文件夹」放到 Windows 桌面上：常态是一个文件夹图标（像原生桌面图标一样**沉在窗口之下**），
**单击展开**成圆角网格，网格里**单击即启动**；支持**拖入 / 拖出 / 拖动排序**，位置与内容重启后保持不变。

> **当前状态：设计阶段。设计文档 v1 已定稿；UI 已按「液态玻璃（Liquid Glass）」重设计为 v2 并产出样板；尚未编写任何产品源代码。**

| 项 | 值 |
|---|---|
| 项目根目录 | `C:\Users\19155\Desktop\MacFolder`（**刻意使用 ASCII 路径**：CMake/MSVC 对非 ASCII 路径易踩编码坑） |
| 选定路线 | 全新自研（不复制 GPL / 无许可证项目代码） |
| 技术栈 | C++20 / Win32 + Direct2D + DirectWrite + WIC |
| 构建 | CMake + Ninja（VS 18 自带，**零新装**） |
| 交付形态 | 免安装单文件 `MacFolder.exe`（可选安装器） |
| 许可证 | 计划 MIT |

## 设计文档

- [Windows桌面程序文件夹-设计-v1.md](docs/Windows桌面程序文件夹-设计-v1.md) —— 目标/非目标、10 条可验证验收标准、交互与视觉规格、
  架构与模块设计、**桌面层 Z 序三级方案（本项目最大技术风险）**、构建布局、里程碑 M1–M5、风险与对策、
  开源项目调研与合规红线。
- [MacFolder-工作流程与批次计划-v1.md](docs/MacFolder-工作流程与批次计划-v1.md) —— **批次化施工流程**：B0–B8 九批、
  每批范围/产出/验证/退出标准/回退点、批次门禁 4 条、批次内 6 步循环、证据规范与模板、
  不注入输入前提下的测试策略、A1–A10 与批次映射、变更与熔断规则、每批需要你参与的事项。
- [MacFolder-UI样式与交互-v1.md](docs/MacFolder-UI样式与交互-v1.md) —— **UI 设计规格 v1**：视觉 tokens（深/浅两套）、
  组件规格、布局尺寸公式、动效时长与曲线、交互状态机与事件迁移表、键盘与无障碍、文案表、7 项观感取舍。
- [MacFolder-UI样式与交互-v2.md](docs/MacFolder-UI样式与交互-v2.md) —— **UI 设计规格 v2（液态玻璃）**：v1→v2 变更对照、
  液态玻璃物理参数表、三条硬规则（禁止玻璃叠玻璃 / 玻璃体必须半透明 / 背景必须有结构）、玻璃控件与设置面板规格、
  开源依赖与合规、样板复现与 URL 参数表、10 项观感取舍。
- [液态玻璃原生落地路径备忘-v1.md](docs/液态玻璃原生落地路径备忘-v1.md) —— **产品端怎么做出这个效果**：
  SVG/Chromium 效果链 → Direct2D 内建效果的一一映射、DXGI 桌面复制抓帧、三条路线（纯原生 / WebView2 混合 / 不可能路线）
  的代价与风险、对 M4 与 B7 批次的影响。**结论：网页实现无法原样进产品，能落地的是效果链。**

## UI 样板（可交互 + 效果图）

**v2 · 液态玻璃（当前）**

- **可交互样板**：[design/MacFolder-UI样板-v2.html](design/MacFolder-UI样板-v2.html) —— 浏览器打开即可玩（需与 `third_party/` 同目录结构）：
  展开/收起、翻页、右键菜单、拖拽排序、主题与网格切换、设置面板、开源玻璃控件、材质对照、规格标注。
- **效果图**（11 张 1440×900 PNG，位于 `design/`）：收起态、展开态、浅色 4×4、规格标注、空态、窗口覆盖（z 序）、
  目标丢失、向右展开、**设置面板**、**开源玻璃控件**、**材质对照（传统毛玻璃 vs 液态玻璃）**。
- **渲染脚本**：[design/render-v2.ps1](design/render-v2.ps1)（Edge 无头渲染，可随时重出图）。
- **自检脚本**：[design/selftest-v2.ps1](design/selftest-v2.ps1)（读回样板自报的运行态，断言主题/玻璃/尺寸，
  并跑点击回归用例 —— 曾有一处"点图标展开失效"的缺陷靠它才被钉住）。
- **第三方库**：[third_party/liquid-glass/](third_party/liquid-glass/PROVENANCE.md) —— `@avenra/liquid-glass` v1.2.0（MIT），
  出处 / 版本 / tarball 与文件哈希 / 合规判定全部记录在 PROVENANCE.md。**只在样板中使用，产品端零依赖。**

**v1（保留作对照）**

- [design/MacFolder-UI样板-v1.html](design/MacFolder-UI样板-v1.html) + [design/render.ps1](design/render.ps1) + `design/MacFolder-UI样板-v1-0N-*.png`（8 张）：
  传统毛玻璃（`blur(30px) saturate(180%)`）版本，用于与 v2 逐场景对照。
  （2026-10-11 已修补"点图标展开失效"的交互缺陷，**仅事件处理，视觉与尺寸零改动** —— 已像素比对证明，
  8 张 PNG 仍逐像素一致，故未重出。分析见 [UI 规格 v2](docs/MacFolder-UI样式与交互-v2.md) §1.2。）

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
├─ .gitignore
├─ docs/
│  ├─ Windows桌面程序文件夹-设计-v1.md
│  ├─ MacFolder-UI样式与交互-v1.md / -v2.md
│  ├─ MacFolder-工作流程与批次计划-v1.md
│  ├─ 液态玻璃原生落地路径备忘-v1.md
│  └─ evidence/              里程碑证据（探针日志、截图）
├─ design/                   UI 样板（v1 传统毛玻璃 / v2 液态玻璃）与渲染脚本
├─ src/
│  ├─ app/                   启动、单实例、命令行、托盘
│  ├─ config/                ConfigStore、原子写
│  ├─ shell/                 IconService、ShortcutService、LaunchService、ShellObserver
│  ├─ ui/                    FolderWindow、Renderer、LayoutEngine、Animator、InputRouter、DropTarget、Theme
│  └─ common/                Dpi、Log、Strings、Json
├─ tools/                    探针与开发辅助（M1 桌面层探针等）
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
| M1 | 桌面层探针 + 钉底窗口 + 托盘 + 单实例 | 未开始（**等设计确认**） |
| M2 | 图标提取与缓存、快捷方式解析、单击启动 | 未开始 |
| M3 | 展开/收起、网格布局、拖放、排序、持久化 | 未开始 |
| M4 | Mac 观感：液态玻璃（折射位移 + 镜面边缘光）、阴影、弹簧动画、分页圆点、深浅色 | 未开始（**需先读[液态玻璃原生落地路径备忘-v1.md](docs/液态玻璃原生落地路径备忘-v1.md)**：v1 规格里的「产品可选 DWM backdrop」在桌面层挂件上不成立，须走桌面抓帧 + Direct2D 效果链） |
| M5 | 多文件夹管理、自启开关、崩溃恢复、打包与验收 A1–A10 | 未开始 |

## 硬约束（编码阶段必须遵守）

1. **不注入**真实鼠标/键盘输入到桌面或他人窗口（不用 `SendInput` / `mouse_event` / `SetCursorPos`，不使用全局钩子）；
2. 不 `SetWindowPos` 他人窗口、不 hook 其他进程；
3. 未经用户同意不写自启动项、不改系统设置；
4. 不复制 GPL / 无许可证项目的任何代码（详见设计文档附录 A 与 C）。

## 待确认（设计文档 §11）

展开方向、网格容量、镜像模式、开机自启、是否显示名称、设置界面复杂度、每文件夹独立外观、数据目录位置 —— 共 8 项。
