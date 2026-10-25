# WinUI 3 + DesktopAcrylicBackdrop 探针

> **历史（2026-10-25 · D76）**：用户决定「**不换了，就用win32**」，本探针**不进入产品**；
> 仅保留为“WinUI 3 Acrylic 可行性”的证据。产品继续 Win32 + D74。

**目的**：验证“WinUI 3 + 系统 Acrylic”能否同时满足 **实时背景 / 截图可见 / 无 WDA**，作为从 Win32 自绘玻璃迁移前的可行性证据。

**结论**：能，但有边界（见下）。

## 工具链（本机实测）

| 项 | 值 |
|---|---|
| .NET SDK | 8.0.426，用户级 `%USERPROFILE%\.dotnet`（本次按用户批准安装） |
| Windows App SDK | `Microsoft.WindowsAppSDK` **1.8.260921001** |
| BuildTools | `Microsoft.Windows.SDK.BuildTools` **10.0.28000.2705** |
| 目标 | `net8.0-windows10.0.19041.0`，`win-x64`，`WindowsAppSDKSelfContained=true` |
| 运行环境 | Windows 11 build **26340.9767**，单屏 1920×1200 |

## 运行

```powershell
$dotnet = "$env:USERPROFILE\.dotnet\dotnet.exe"
& $dotnet build -c Release
.\bin\Release\net8.0-windows10.0.19041.0\win-x64\WinUiAcrylic.exe
```

- 默认：`DesktopAcrylicBackdrop` + 无标题栏（保留 DWM 框架、边框染透明）。
- `--no-acrylic`：不透明深色底，做 A/B 对照。
- `--accent`：无边框 + `SetWindowCompositionAttribute` 的实验分支；**本机失败**（黑色，不推荐）。

## 实测结果

1. **实时模糊成立**：窗口后面放黑白斜条纹窗口时，窗口内是均匀灰（黑白被实时平均），窗口外条纹清晰；换成红色窗口时窗口内呈红色。没有抓屏、没有 WDA。
2. **截图可见**：上面两张截图都是普通屏幕抓取，窗口在画面里。
3. **完全无边框会破坏 Acrylic**：`OverlappedPresenter.SetBorderAndTitleBar(false, false)` 时 `DesktopAcrylicBackdrop` 退回纯色（灰/白）。
4. **可用的近无边框**：保留 DWM 框架、去掉标题栏（`SetBorderAndTitleBar(true, false)`），再用 `DWMWA_BORDER_COLOR = DWMWA_COLOR_NONE` 隐藏边框；Acrylic 仍然生效，截图里没有标题栏/边框。
5. **系统 Acrylic 是深色磨砂，不是 v5 折射**：默认 tint 较重，观感偏“灰玻璃”；需要更透的话要改用 `DesktopAcrylicController` 自定义 `TintColor/TintOpacity/LuminosityOpacity`（下一步）。

![条纹背景下的实时模糊](acrylic-stripes.png)

![无边框 + 红窗背景（Acrylic 生效）](acrylic-red-borderless.png)

## 尚未验证 / 迁移风险

- **owner=Progman 桌面层**：WinUI 3 窗口能否保持“浮在图标上、不盖普通窗口”的挂件语义，未测。
- **完全无边框**：当前靠 1px DWM 框架隐藏；若产品必须零非客户区，需要 `DesktopAcrylicController` 或 WGC 方案另测。
- **自定义观感**：Acrylic 只有系统磨砂，没有 v5 的软边/折射/色散；软边可以用 XAML `Border` 叠加，折射不行。
- **迁移成本**：现有 C++ Win32 的布局/动画/拖放/托盘/设置/854 门禁不能直接复用；这是数周级重写，不是替换一个渲染函数。

## 文件

| 文件 | 作用 |
|---|---|
| `WinUiAcrylic.csproj` | 工程与包版本 |
| `App.xaml(.cs)` | 应用入口、深色主题 |
| `MainWindow.xaml(.cs)` | 窗口、Acrylic、近无边框、A/B 开关 |
| `acrylic-stripes.png` | 实时模糊证据（条纹背景） |
| `acrylic-red-borderless.png` | 近无边框 + 红色背景证据 |
