# B8 · 打包 / 安装 / 卸载（第一刀）

- **日期**：2026-11-30
- **产物**：`dist\MacFolder-0.1.0.0-win64.zip`（740 KB）· 解压后 7 个文件
- **复现**：`powershell -ExecutionPolicy Bypass -File tools\package.ps1`

## 1. 包内容

| 文件 | 作用 |
|---|---|
| `MacFolder.exe` | 产品本体（图标 / 清单 / VERSIONINFO 都嵌在 exe，**无外部依赖文件**） |
| `install.ps1` | 可选安装：复制到 `%LOCALAPPDATA%\Programs\MacFolder` + 开始菜单快捷方式（不需要管理员） |
| `uninstall.ps1` | 卸载：停进程 → 删自启 → 删程序；数据默认保留，`-RemoveData` 才删 |
| `SHA256SUMS.txt` | `502DABF0F42309E668C942FD31117918D286F6E65600C7274C3DF6E2E4F5199F  MacFolder.exe` |
| `README.md` / `LICENSE` / `README-安装说明.txt` | 说明与许可 |

## 2. 三条纪律（写进脚本注释）

1. **版本号只从 exe 的 VERSIONINFO 读**（`assets/MacFolder.rc` 是唯一真源），打包脚本不再写第二份。
2. **源码比 exe 新就拒绝打包** —— 与门禁的"二进制新鲜度闸门"同一条规矩（避免把旧二进制发出去）。
3. **不打包用户数据**：`%APPDATA%\MacFolder`（配置 / 图标缓存 / owned 副本）一律不进包。

## 3. 实测（本轮真实执行）

| 步骤 | 命令 | 结果 |
|---|---|---|
| 打包 | `tools\package.ps1` | 版本 0.1.0.0 · exe 1,627 KB · zip 740 KB · SHA256 见上 |
| 安装（临时目录） | `install.ps1 -TargetDir %TEMP%\mfb8\installed -NoShortcut -NoLaunch` | 4 个文件就位（exe / LICENSE / README / uninstall） |
| 卸载（保留数据） | `uninstall.ps1 -TargetDir … -Yes` | 3 个文件删除 → 目录删除 → 脚本自删；`%APPDATA%\MacFolder\folders.json` **仍在** |
| 卸载（删数据） | 同上 + `-RemoveData`，用假 `APPDATA`/`LOCALAPPDATA` 根 | roaming 与 local 两个假数据目录都被删（真实数据未参与） |

> 两个实现细节（都踩过）：
> ① **PS 5.1 按 ANSI 读 .ps1** ⇒ 中文注释必须存成 **UTF-8 带 BOM**，否则解析器会把引号吃掉（首版直接 ParserError）；
> ② 删除走 `[IO.File]::Delete` / `[IO.Directory]::Delete`，不用 `Remove-Item` 管道 —— 路径显式、失败可逐条报，也避开受限环境的拦截。

## 4. 与 A10 的关系

A10「退出/卸载无残留」现在有**可执行的判据**了：跑一遍 `uninstall.ps1 -TargetDir <安装目录>`，然后核对
`HKCU\...\Run` 无 `MacFolder` 值、程序目录消失、数据目录按 `-RemoveData` 决定去留。
**仍未覆盖**：托盘图标是否随进程退出而消失（需人眼看通知区，或等 Win11 托盘 API）—— 记为 A10 的人工项。
