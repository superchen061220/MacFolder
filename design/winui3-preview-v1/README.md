# WinUI 3 静态预览 v1（草稿 · 已暂停）

> **历史（2026-10-25 · D76）**：用户决定「**不换了，就用win32**」，本预览**不采用**；
> 保留为草稿/截图记录。产品继续 Win32 + D74。

> **状态**：用户 2026-10-25 说「算了不改了先这样」——本目录**保留为草稿**，不是定稿，也不代表产品已迁移。
> 产品仍是 Win32 + D74；D75 只是方向。

## 它是什么

- WinUI 3 + `DesktopAcrylicBackdrop`（自定义 `DesktopAcrylicController` 降 tint）
- 324×440 DIP 面板（125% DPI 下 405×550 物理像素），30 圆角
- 3×3 九项 + 标题 + 分页点
- 软边（双层白边）+ 顶部面光 + 深色 scrim
- **没有折射/色散/自绘模糊**（系统 Acrylic 提供实时磨砂）

## 运行

```powershell
$dotnet = "$env:USERPROFILE\.dotnet\dotnet.exe"
& $dotnet build WinUi3Preview.csproj -c Release
.\bin\Release\net8.0-windows10.0.19041.0\win-x64\WinUi3Preview.exe
```

- `--no-acrylic`：不透明深色底，A/B 对照
- `--no-round`：不裁圆角（对照 Acrylic 方形底）

## 截图

![预览](preview.png)

## 已知问题（未修，按用户要求暂停）

1. Acrylic tint + 深色 scrim 仍偏灰；白字在浅色壁纸上对比度一般。
2. 圆角靠 `SetWindowRgn` 裁窗口；Acrylic 本身仍是方形，边缘可能有硬切感。
3. 没有展开/收起动画，也没有 `owner=Progman` 桌面层接线。
4. 系统 Acrylic 不是 v5 的软边折射；本预览只保留 v5 的软边/面光语言。
