# MacFolder

MacFolder 是 Windows 桌面上的程序文件夹。把常用程序、快捷方式和文件拖到图标块里，单击展开网格，再单击条目启动。每个文件夹都有自己的名称、位置和条目顺序。

[当前状态与待验收项](docs/current-status.md) · [文档索引](docs/README.md) · [问题登记](docs/known-issues.md) · [MIT 许可](LICENSE)

## 使用

运行 `MacFolder.exe`，从托盘菜单新建文件夹、打开设置或退出。配置默认保存在 `%APPDATA%\MacFolder\folders.json`。

网格设置决定列数和每页容量。单页只显示用到的行，多页翻动时保持相同高度。例如选择 5×4，9 个条目只占两行，21 个条目分为两页，两页均为四行。

| 操作 | 效果 |
|---|---|
| 单击图标块或按 `Esc` | 单击切换展开状态，`Esc` 收起当前文件夹 |
| 拖入 `.exe` | 添加程序引用，原文件留在原处 |
| 拖入快捷方式或文档 | 后台创建受管副本，完成后保存条目。复制期间不能移除该条目 |
| 拖动条目或右键单击 | 调整顺序，或从菜单重命名、移除引用 |
| `Ctrl+Z` | 撤销当前文件夹最近一次支持撤销的操作。退出后不保留撤销记录 |
| `Ctrl+Alt+Space` | 默认显示或隐藏全部文件夹，可在设置中更改 |

## 构建与检查

使用 Windows、MSVC x64、Windows SDK、CMake 3.20 或更高版本及 Ninja。项目使用 C++20。在仓库根目录执行以下命令。

```bat
tools\build-b1.cmd Release
build\bin\MacFolder.exe
```

开发构建包含测试探针。使用 PowerShell 7 执行 `pwsh -NoProfile -File tools\agent\check.ps1`，增量构建并检查配置与布局。

在已加载 MSVC 的终端中，也可以依次运行 `cmake --preset <名称>` 和 `cmake --build --preset <名称>`。全新 CMake 配置默认关闭探针。

| 预设 | 输出目录 | 用途 |
|---|---|---|
| `dev` | `build` | 带探针的 Release 开发构建 |
| `test` | `build-test` | 独立构建并执行配置、布局检查 |
| `experimental` | `build-experimental` | 带探针的 Debug 实验构建 |
| `release` | `build-slim` | 不含探针的发布构建 |

## 发布打包

保留上面的开发构建，再构建发布版，核对两版的探针行为后打包。

```bat
tools\build-b1.cmd slim
pwsh -NoProfile -File tools\recheck\check-build-modes.ps1
powershell -ExecutionPolicy Bypass -File tools\package.ps1
```

发布程序位于 `build-slim\bin\MacFolder.exe`。打包脚本默认从 `build-slim` 读取，产物写入 `dist`。

解压后可直接运行，也可按需执行包内的 `install.ps1`。A4 验收使用 `pwsh -NoProfile -File tools/bench.ps1 -Slim -ResourcesOnly -Seconds 300 -Tag A4`，分别采样收起和展开状态的私有工作集、总工作集及 CPU。

## 开发约束

- 不向桌面或他人窗口注入真实输入，不使用全局钩子，不移动他人窗口或挂钩其他进程。
- 未经用户同意不写自启动项、不改系统设置。
- 不复制 GPL 或无许可证代码。第三方材料的来源见 [液态玻璃参考](third_party/liquid-glass/PROVENANCE.md) 和 [liquid-gl 参考](third_party/liquid-gl/PROVENANCE.md)。

技术依据见 [设计决策](docs/decisions-v4.md) 和 [批次计划](docs/MacFolder-工作流程与批次计划-v8.md)。历次开发记录保存在 [旧版 README 归档](docs/README-history-20261223.md)。
