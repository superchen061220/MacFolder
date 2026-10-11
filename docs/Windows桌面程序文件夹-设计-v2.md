# Windows 桌面「程序文件夹」（macOS 风格）设计 · v2

| 项 | 值 |
|---|---|
| 版本 | **v2**（＝ v1 全文 + 全部已知更正；**取代 v1**） |
| 日期 | 2026-10-11 |
| 状态 | **设计待确认（D1–D13 见 [decisions.md](decisions.md)）—— 尚未编写任何代码** |
| 取代 | `Windows桌面程序文件夹-设计-v1.md`（2026-10-11 删除；本版逐条吸收其更正） |
| 关联 | [MacFolder-UI样式与交互-v2.md](MacFolder-UI样式与交互-v2.md) · [MacFolder-工作流程与批次计划-v2.md](MacFolder-工作流程与批次计划-v2.md) · [液态玻璃原生落地路径备忘-v1.md](液态玻璃原生落地路径备忘-v1.md) · [decisions.md](decisions.md) · [known-issues.md](known-issues.md) |
| 目标平台 | Windows 10 22H2 / Windows 11 x64（本机实测 Windows 11 Pro for Workstations 25H2, build 26220.9606） |
| 选定路线 | **全新自研**（不使用 GPL / 无许可证项目的代码） |
| 选定技术栈 | **C++ / Win32 + Direct2D + DirectWrite + WIC** |
| 交付形态 | 免安装单文件 `MacFolder.exe`（可选安装器） |
| 许可证建议 | MIT（自研，可自证清白） |

> **本版相对 v1 的更正（只改事实与契约，不删设计内容）**
> ① §2 标题去掉"可机器验证"；**A1** 验证方式改为程序内 API（不注入输入）；**A3** 口径统一为 ≥95% 帧 ≤16.7ms 且 P99 ≤20ms；新增 **A11（拖出/内部排序）** 与 **A12（每显示器独立位置）**；
> ② §3/§4 圆角 22/28 → **24/30**、展开 260ms → **300ms**、悬停 80ms → **90ms**，并改指 **UI-v2 §1/§3.1/§3.2** 为唯一有效口径（v1 的取代标注曾指错章节，且把 v1 旧值写成 v2 新值）；
> ③ §4 **删除"可选系统亚克力 / DWM backdrop"**（[备忘 §4](液态玻璃原生落地路径备忘-v1.md) 已否定），材质口径改为"**保底自绘必做 + 真折射为目标**"；
> ④ §6.2/§9 证据命名统一为 `B1-*`，并把**四支探针**（desktop-layer / duplication / dwm-backdrop / glass-chain）写进 M1/B1 范围；
> ⑤ §8 删除与"零第三方依赖"自相矛盾的 vendored 条目；`tools/` 改为已落地的三支脚本（`env-check` / `regression` / `prove-gate-can-fail`）+ B4 产出的 `bench.ps1`；
> ⑥ §11 的 8 项开放问题并入 [decisions.md](decisions.md)（D1–D8），并新增 D9–D13。

---

## 1. 目标与非目标

### 1.1 目标

在 Windows 桌面上创建**若干「程序文件夹」**，行为对齐 macOS：

1. 常态是**一个文件夹图标**，像原生桌面图标一样**沉在普通窗口之下、壁纸之上**；
2. **单击展开**成圆角网格面板（Launchpad 文件夹观感），**再点收起**；
3. 网格里**单击任意项直接启动**（.lnk / .exe / .url / 文档 / UWP 应用）；
4. 可以把桌面上的快捷方式**拖进去**、从面板里**拖出来**、面板内**拖动排序**；
5. 位置、内容、外观**重启后保持不变**；
6. 界面中文优先，中文/emoji/超长文件名正常。

### 1.2 非目标（明确不做）

- 不做完整 shell 替换（如 Cairo 那种接管桌面/任务栏）；
- 不做文件管理器、不做文件搜索、不做图片/视频预览；
- **不 hook Explorer 的桌面图标列表**（`SysListView32`）、不动用户现有桌面图标；
- 不做云同步/备份/账号；
- **不使用全局键鼠钩子**（`WH_MOUSE_LL`/`WH_KEYBOARD_LL`）——本机明确禁止向桌面注入输入；
- 不修改其他进程的窗口（`SetWindowPos` 只作用于本程序自己的窗口）；
- 未经用户同意不写自启动项、不改系统设置。

---

## 2. 需求 → 验收标准（逐条可验证；标注【人工】的项需人眼/手感确认）

| # | 验收标准 | 验证方式 |
|---|---|---|
| A1 | 单击启动成功率 100%，启动后无残留子进程 | `--test-launch` **程序内 API** 连续调用 100 次 + 进程快照对比（**不注入真实输入**，见附录 C） |
| A2 | 拖入 `.lnk` 后 ≤300ms 出现在面板并已落盘 | 拖放脚本 + 计时日志 |
| A3 | 展开/收起动画 ≥95% 帧 ≤16.7ms 且 P99 ≤20ms（无可感卡顿） | 帧时日志（`tools/bench.ps1`，B4 产出） |
| A4 | 空闲 CPU < 0.5%、工作集 < 40MB（3 个文件夹、共 30 项） | 任务管理器 / `Get-Process` 采样 5 分钟 |
| A5 | 强杀进程后重启，位置与内容零丢失 | `taskkill /F` 后重启，配置比对 |
| A6 | 125% / 150% / 200% 缩放 + 双屏 + 主副屏切换不错位、不模糊 | **【人工】** 手动 + 截图比对 |
| A7 | 目标被删除的条目灰显、可提示、不崩溃 | 删除被引用文件后观察 |
| A8 | 中文、emoji、45 字超长名显示正常（截断 + tooltip；截断策略见 [decisions.md](decisions.md) D5） | 构造用例文件夹 |
| A9 | Win+D（显示桌面）、全屏独占游戏、UAC 弹窗后能正确隐藏与恢复 | **【人工】** 逐项手动验证 + 日志 |
| A10 | 卸载/退出后无残留：HKCU Run、`%APPDATA%`、托盘项全部干净 | 卸载脚本 + 注册表/文件系统检查（**首次通过批次 = B8**；自启项由 B6 建立） |
| **A11** | **拖出到资源管理器 + 面板内拖动排序 50 次零丢失，顺序落盘正确** | 程序化 OLE 拖放 + 顺序校验（批次 B5） |
| **A12** | **每个显示器独立记忆位置；拔插 / 换主屏后窗口回收到可见区域** | 拔插 / 换主屏后位置校验（批次 B4） |

---

## 3. 交互规格

| 场景 | 规格 |
|---|---|
| 常态外观 | 96×96 DIP 圆角方形（**圆角半径 24 DIP**，v2 值），内部 3×3 **内容微预览**（各 24 DIP） |
| Z 序 | 普通窗口之下、壁纸之上；不占 Alt+Tab；不出现在任务栏 |
| 展开 | 单击图标 → **300ms** 弹性动画展开网格；图标锚点保持不动，网格**向下**（可配向右，见 [decisions.md](decisions.md) D1）生长 |
| 收起 | 单击图标 / 单击面板外 / 按 `Esc` / 启动成功后（可配） |
| 网格 | 默认 3×3，可配 3×3 / 4×4 / 5×4（默认值见 [decisions.md](decisions.md) D2）；格子 92×92 DIP（图标 48 + 名称一行/两行） |
| 启动 | **单击**即启动；按住 `Ctrl` 单击 = 打开所在文件夹；`Shift` 单击 = 以管理员身份运行（弹 UAC） |
| 满员 | 超过容量 → 分页（底部小圆点，Mac 风格）；可选滚动模式 |
| 拖入 | 资源管理器拖文件到图标或面板 → 加入（拖到已有条目上 = 插入到该位置） |
| 拖出 | 面板内条目拖到桌面/资源管理器 = 复制出去（`.lnk` 则移动并提示） |
| 排序 | 面板内拖动排序，写入配置；右键可切"按名称 / 自定义 / 最近使用" |
| 右键菜单 | 展开/收起 · 重命名 · 换图标 · 排序方式 · 打开数据文件夹 · 添加新文件夹 · 设置 · 退出 |
| 空态 | 空文件夹展开显示虚线空槽 + "把快捷方式拖进来"提示 |
| 坏条目 | 灰显 + tooltip 显示原路径；点击弹出"目标已丢失，是否移除？" |
| 键盘 | `Esc` 收起；展开后 `1–9` 启动第 N 项；`Tab` 切换焦点（可选） |
| 多实例 | 1 个进程托管 N 个文件夹；托盘图标提供总开关；可选开机自启（**默认关**） |
| 多屏 | 每个显示器独立记忆位置；显示器拔插后位置校正回可见区域 |

---

## 4. 视觉规格（Mac 观感）

| 元素 | 规格 |
|---|---|
| 图标底 | ~~圆角 22%、填充 `#FFFFFF` 12% 或深色 `#1C1C1E` 82%、1px 内描边 8% 白~~ → **已作废，见下方取代说明** |
| 阴影 | 双层：0/2/6 blur 20% + 0/8/24 blur 25% |
| 面板底 | **圆角 30 DIP** + **1px `rgba(255,255,255,.34)` 亮边** + 顶缘高光 inset + 底缘暗边；材质见 [UI 规格 v2 §2/§4](MacFolder-UI样式与交互-v2.md)（液态玻璃） |

> **⚠ 本节的 v1 旧值已被取代（本条为 v2 修正版；v1 的旧标注曾指错章节、且把 v1 旧值写成 v2 新值）**
> 唯一有效口径 = [MacFolder-UI样式与交互-v2.md](MacFolder-UI样式与交互-v2.md) 的 **§1 变更对照表 / §3.1 玻璃材质 tokens / §3.2 v1 颜色项的去向 / §2 物理参数表**：
> - **图标底**：v2 §3.2 的结论是"**条目图标用条目自带色，图标本体不上玻璃**"；此处的灰渐变 `rgba(88,88,92,.86) → rgba(44,44,48,.86)` 是 **v1 的值**，不是 v2 的值。
> - **面板描边**：v1 的 `1px rgba(255,255,255,.10)` 在 v2 提亮为 **`--glass-line = rgba(255,255,255,.34)`**；"无边框"作废。
> - **圆角 / 动效**：`tile-radius` 22 → **24**、`panel-radius` 28 → **30**；展开 **260ms → 300ms**；悬停 **80ms → 90ms**。
> - **DWM backdrop / 系统亚克力**：在桌面层挂件上**不成立**（挂件背后只有壁纸，没有"窗口背景"可供 DWM 模糊）——见 [备忘 §4](液态玻璃原生落地路径备忘-v1.md)。**该选项已从 B7/B7a 范围删除。**

| 材质 | **保底（必做）**：自绘 α 混合 + 亮边 + 镜面高光（不依赖抓帧）；**目标**：DXGI 桌面复制抓帧 + D2D 效果链（`GaussianBlur` / `DisplacementMap` / `Saturation` / `Blend`），是否进 B7a 由 B1 探针结论决定（见 [decisions.md](decisions.md) D13） |
| 图标 | 256px 提取后缩放到 48 DIP 显示，Lanczos/高质量缩放 |
| 名称 | DirectWrite，Segoe UI Variable / 微软雅黑 UI，11 DIP，白色或深色 + 1px 描边保证可读 |
| 展开动画 | **300ms**，`cubic-bezier(0.16, 1, 0.3, 1)`（近似弹簧），透明度 0→1、缩放 0.92→1 |
| 悬停 | 玻璃高光：内高光 `inset 0 1px 0 rgba(255,255,255,.16)` + 7% 描边，**90ms**（v2 起不叠半透明底，避免"玻璃叠玻璃"） |
| 主题 | 深色/浅色/跟随系统（`AppsUseLightTheme` 注册表读取） |
| 语言 | 简体中文 + 英文（字符串表，`assets/strings.zh-CN.json`） |

---

## 5. 总体架构

```
MacFolder.exe（单实例，托盘常驻）
├── App                     启动、命令行、单实例、生命周期、DPI 感知
├── ConfigStore             %APPDATA%\MacFolder\folders.json（原子写 + 备份 + 迁移）
├── IconService             IShellItemImageFactory → PNG 缓存（含 DPI 变体）
├── ShortcutService         IShellLinkW / IPersistFile（解析名称/参数/工作目录/图标）
├── LaunchService           ShellExecuteEx（含 UWP、管理员、带参、失败处理）
├── ShellObserver           ReadDirectoryChangesW / SHChangeNotify 监听 → 局部刷新（去抖 300ms）
├── TrayHost                Shell_NotifyIcon（菜单、提示、退出）
└── FolderWidget × N        每个程序文件夹一个无边框分层窗口
    ├── DesktopLayer        Z 序钉底（见 §6）
    ├── Renderer            D2D/DWrite 渲染（圆角、阴影、模糊、文字）
    ├── LayoutEngine        网格/分页/间距/DPI 换算
    ├── Animator            帧驱动动画（展开/收起/悬停/分页）
    ├── InputRouter         单击/双击/右键/滚轮/键盘
    └── DropTarget          IDropTarget 拖入 + IDataObject 拖出 + 内部排序
```

### 5.1 线程模型

- **UI 线程**：窗口消息 + 渲染（D2D 单线程即可，避免跨线程资源争用）。
- **Worker 线程池**：图标提取（COM，`CoInitializeEx(APARTMENTTHREADED)`）、`.lnk` 解析、目录枚举、配置落盘（写临时文件 + `ReplaceFile`）。
- 渲染节奏：展开期间用 `DwmFlush()` 对齐 vblank 驱动；静止时完全不重绘（0% 空闲 GPU/CPU）。

### 5.2 消息流（单击启动）

```
WM_LBUTTONUP → InputRouter 命中测试 → LaunchService.Launch(item)
   → ShellExecuteEx(SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_INVOKEIDLIST)
   → 成功：Animator.Collapse()  失败：Toast + 定位到所在文件夹
```

---

## 6. 桌面层 Z 序方案（本项目最关键的技术风险）

### 6.1 三层阶梯（按优先级实测）

| 方案 | 做法 | 适用/风险 |
|---|---|---|
| **L1（首选）** | `FindWindow("Progman")` → 向 Progman 发 `0x052C` 促使生成 `WorkerW` → 找到承载 `SHELLDLL_DefView` 的 WorkerW → `SetParent(我们的窗口, 相邻 WorkerW)` | 最贴近原生桌面：随"显示桌面"一起开关；**Win11 24H2+ 结构有变动，必须实测** |
| **L2（回退）** | 不改变父子关系，用 `WM_WINDOWPOSCHANGING` 拦截把自己压到 `HWND_BOTTOM`，并在 shell 事件后重新压底 | 稳定但"显示桌面"时表现需单独处理 |
| **L3（兜底）** | 窗口始终置底 + 全屏检测（`SHQueryUserNotificationState`）时隐藏 | 最简单，观感略逊 |

### 6.2 B1 决定性实验（必须先做，产出证据）

`MacFolder.exe` 需输出并落盘**四支探针**：`--probe-desktop-layer`（本节 1–6 项）、`--probe-duplication`（抓帧成功率 / 目标格式 / 每帧 `AcquireNextFrame` 延迟 / 多屏与 HDR 返回值 / `WDA_EXCLUDEFROMCAPTURE` 自反馈）、`--probe-dwm-backdrop`（把"桌面层挂件上 DWM backdrop 不生效"从【推断】升为实测）、`--probe-glass-chain`（96×96 与 524×436 两极值下跑一次完整 D2D 效果链并计时）。

`--probe-desktop-layer` 的输出项：

1. 枚举 `Progman` / `WorkerW` / `SHELLDLL_DefView` 的句柄、类名、父子关系、`WS_EX_*` 样式；
2. 尝试 L1 `SetParent`，记录返回值与 `GetLastError()`；
3. 挂载后：`Alt+Tab` 列表是否含本窗口、任务栏是否出现、`Win+D` 后是否随桌面一起隐藏/恢复；
4. 打开一个最大化的普通窗口，检查本窗口是否被覆盖（正确行为：被覆盖）；
5. 打开全屏独占应用（可选），检查是否被遮挡或闪烁；
6. 多显示器 + 150% 缩放下重复 1–3。

产物：`docs/evidence/B1-desktop-layer-<yyyyMMdd-HHmm>.log`（其余三支同理：`B1-duplication-*` / `B1-dwm-backdrop-*` / `B1-glass-chain-*`）+ 截图。**只有 L1 通过才继续；否则按 L2 设计。**

---

## 7. 关键模块设计

### 7.1 ConfigStore

```jsonc
// %APPDATA%\MacFolder\folders.json
{
  "schema": 1,
  "folders": [
    {
      "id": "g-01",
      "name": "游戏",
      "monitor": "\\\\.\\DISPLAY1",
      "x": 120, "y": 640,
      "appearance": { "theme": "auto", "grid": "3x3", "expand": "down" },
      "source": { "mode": "owned", "path": "C:\\Users\\19155\\Desktop\\.macfolder\\g-01" },
      "items": [
        { "path": "C:\\ProgramData\\...\\Steam.lnk", "order": 0, "display": "", "icon": "" }
      ]
    }
  ]
}
```

- **两种数据源模式**：
  - `owned`（默认）：程序自己管理一个数据目录（默认隐藏），条目由程序增删；
  - `mirror`（可选）：镜像一个**真实文件夹**（如 `桌面\游戏`），用户既能在面板里拖，也能在资源管理器里丢文件。
- **原子写**：写 `folders.json.tmp` → `FlushFileBuffers` → `ReplaceFile`；保留 `folders.json.bak`（上一个版本）。
- **迁移**：`schema` 版本号 + 单向升级函数表。

### 7.2 IconService

```
SHCreateItemFromParsingName(path) → IShellItemImageFactory::GetImage(
    {256,256}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK) → HBITMAP → WIC PNG → 缓存
```
- 缓存键：`sha1(路径 + mtime + size + 目标 .lnk 的 mtime)`；目录：`%APPDATA%\MacFolder\icons\`。
- UWP/Store 应用：`.lnk` 存在时按其目标取图标；无 `.lnk` 时用 `IApplicationActivationManager` 的场景另加白名单（v1 可只支持 `.lnk`）。
- 高 DPI：缓存 256px 单份，落屏时按 DPI 缩放；若 200% + 大图标出现模糊，再引入 128/256/512 多档。

### 7.3 ShortcutService

- `IShellLinkW` + `IPersistFile::Load` 读取：`GetPath(SLGP_RAWPATH)`、`GetArguments`、`GetWorkingDirectory`、`GetIconLocation`、`GetDescription`。
- 显示名优先级：用户自定义 > `.lnk` 的 `GetDescription` > 去掉 `- 快捷方式` 后缀的文件名。
- 目标失效检测：`GetFileAttributesW` 失败 → 标记 `missing`。

### 7.4 LaunchService

- `ShellExecuteEx`，`SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_INVOKEIDLIST`；`.lnk` 直接执行以保留参数/工作目录/起始位置。
- 管理员运行（`Shift` 单击）：`ShellExecuteEx` + `runas` 动词（失败即放弃，不静默提权）。
- 失败处理：`Shell_NotifyIcon` 气泡 + 高亮该条目 3 秒 + 提供"打开所在文件夹"。

### 7.5 ShellObserver

- `owned` 模式：`ReadDirectoryChangesW`（本程序是唯一写入者，成本低、可靠）；
- `mirror` 模式：同上，并在自身写入后抑制回声（写操作打时间戳，300ms 内忽略同路径事件）。
- 去抖 300ms 合并批量变化，只重绘受影响格子。

### 7.6 FolderWidget（窗口）

- 样式：`WS_POPUP`，扩展样式 `WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`（展开时按需去掉 `NOACTIVATE` 以接收键盘）；**不用** `WS_EX_TRANSPARENT`。
- 透明与合成（两条路线，M1 用路线 1）：
  - **路线 1**：`WS_EX_LAYERED` + `UpdateLayeredWindow`（简单、全窗 α、CPU 合成，适合小面积）；
  - **路线 2（B7a 评估）**：**DirectComposition** + D2D swapchain（GPU 合成、更顺滑；工作量更大）。
- 命中测试：自绘命中表（每条目矩形 + 圆角图标区），不用子窗口（避免闪烁与 Z 序问题）。
- 面板外点击收起：展开时 `SetCapture` 或临时注册 `WM_ACTIVATE`/`WM_KILLFOCUS`，**不使用全局钩子**。

### 7.7 LayoutEngine

- 以 DIP 为单位计算，落屏乘 `GetDpiForWindow()`；
- 网格：`cols × rows`（3×3/4×4/5×4），间距 8 DIP，格子 92×92 DIP；
- 分页：`perPage = cols*rows`，底部圆点 6 DIP；
- 展开方向 `down`（默认，锚点左上不动）/ `right`。

### 7.8 Animator

- 时间驱动：`QueryPerformanceCounter` 取 Δt，缓动 `1 - pow(1-t, 3)` 或 cubic-bezier 近似；
- 帧对齐：`DwmFlush()`；
- 属性：位置、尺寸、透明度、缩放、悬停高亮；
- 动画结束后停止计时器（`SetTimer` 只在动画期间存在）。

### 7.9 DropTarget

- 拖入：实现 `IDropTarget`，`RegisterDragDrop(hwnd, this)`；格式 `CF_HDROP`（+ `CF_UNICODETEXT` 作为 URL 快捷方式兜底）。
- 判定：`.lnk/.exe/.url/文档` 直接加入；**文件夹**询问"加入为子文件夹（v2）还是忽略"；对 `.exe` 默认创建指向它的条目（不复制实体，避免大文件搬运）。
- 拖出：`IDataObject` + `DoDragDrop`，提供 `CF_HDROP`（`Preferred DropEffect` 决定复制/移动）。
- 内部排序：不启动 OLE 拖放，直接用鼠标捕获 + 落点动画（更跟手）。

### 7.10 TrayHost / 单实例 / 自启

- 托盘：`Shell_NotifyIconW` + `WM_APP+1` 回调；菜单项：显示全部 / 隐藏全部 / 新建文件夹 / 设置 / 退出。
- 单实例：`CreateMutexW(L"Global\\MacFolder.SingleInstance")` + 命名管道把"打开设置"等指令转给首实例。
- 自启：`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`，**默认关闭**，由用户显式打开。

---

## 8. 构建与工程布局（零新装，全部实测可用）

| 组件 | 实测路径/版本 |
|---|---|
| 编译器 | `C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231\bin\Hostx64\x64\cl.exe`（`cl` 报 19.51.36257） |
| 环境脚本 | `...\VC\Auxiliary\Build\vcvars64.bat` ✅ |
| CMake | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe` → **4.3.1-msvc1** ✅ |
| Ninja | `...\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe` ✅ |
| MSBuild | `...\MSBuild\Current\Bin\MSBuild.exe`（18.10.1）✅ |
| Windows SDK | `C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0`（`d2d1_3.h` / `dwrite_3.h` / `wincodec.h` / `shobjidl_core.h` / `dwmapi.h` / `shellscalingapi.h` 均在）✅ |
| .NET SDK | **无**（`dotnet --list-sdks` = 0）→ 与本方案无关 |
| Rust / cargo | **无** → 不使用 Tauri 路线 |

```
macfolder/
├─ CMakeLists.txt                 # /W4 /permissive- /std:c++20, UNICODE
├─ src/
│  ├─ main.cpp
│  ├─ app/        App, SingleInstance, CommandLine, Tray
│  ├─ config/     ConfigStore, AtomicFile
│  ├─ shell/      IconService, ShortcutService, LaunchService, ShellObserver
│  ├─ ui/         FolderWindow, Renderer, LayoutEngine, Animator, InputRouter, DropTarget, Theme
│  └─ common/     Dpi, Log, Strings, Json（自研最小读写器）
├─ assets/        icon.ico, strings.zh-CN.json, strings.en.json
├─ tools/         env-check.ps1 · regression.ps1 · prove-gate-can-fail.ps1（已落地）；
│                 bench.ps1 由 B4 产出；探针以 `--probe-*` 开关内置在 exe 内，不单独建目录
└─ docs/          设计 · UI 规格 · 批次计划 · decisions · known-issues · evidence/
```

**构建命令（示例）**

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

依赖策略：**零第三方依赖**（JSON 用自研最小读写器），避免引入包管理器与网络依赖。样板用的 `third_party/liquid-glass/` 只服务 `design/`，**产品端不引用**。

---

## 9. 里程碑（每步含产物与验证）

| 里程碑 | 对应批次 | 内容 | 产物 | 验证 |
|---|---|---|---|---|
| **M1** | B1 | 桌面层骨架：**四支探针** + 钉底窗口 + 托盘 + 单实例 | `B1-*.log`（四份）+ 截图 | §6.2 的 6 项实验全过 + 抓帧 / 效果链可行性结论 |
| **M2** | B2′ | 图标与启动：IconService / ShortcutService / LaunchService | `--probe-icons` 导出 20 个 PNG；`--test-launch` 100 次 | A1、A7、A8 |
| **M3** | B4 / B5 / B6 | 展开、网格、拖放、排序、持久化 | 面板可用，配置落盘 | A2、A3、A5、A6、A11、A12 |
| **M4** | B7a / B7b | Mac 观感：**材质链**（抓帧 + D2D 效果链；保底自绘必做）、阴影、弹簧动画、分页圆点、浅/深色 | 材质对照截图 + 截图矩阵 | A3、A4、A6、A8 |
| **M5** | B8 | 收尾：多文件夹管理、自启开关、崩溃恢复、打包 | 单文件 exe（可选安装器） | A9、A10 与全部验收 |

---

## 10. 风险与对策

| 风险 | 影响 | 对策 |
|---|---|---|
| Win11 25H2 桌面层结构变化，L1 挂载失败 | 观感达不到"像原生图标" | 已设计 L2/L3 回退；M1 先实验再决定 |
| 与现有桌面工具冲突（Winstep Nexus、DeskBox 残留、MuMu、Lossless Scaling） | Z 序争夺、闪烁 | 检测同类进程并提示；不注册全局钩子；只动自己的窗口 |
| 无签名 exe 被杀软/SmartScreen 拦截 | 无法运行/发布 | 本机自用不发布；如需发布则代码签名（另议） |
| 分层窗口 + 大面板的 CPU 合成开销 | 展开时掉帧 | M4 评估切 DirectComposition；限制面板面积；静止不重绘 |
| 拖放与 UAC/管理员进程交互 | 拖放被 UIPI 阻断 | 拖放只依赖资源管理器一侧（同权限），不跨完整性级别 |
| 你机器上残留的 DeskBox 自启项（指向已失效路径） | 无关但干扰排查 | 记录在案，**是否清理由你决定** |
| `--probe` 类实验影响你的桌面 | 打扰使用 | 探针默认在右下角小尺寸运行、5 秒后自退、写入日志后结束 |

---

## 11. 待你确认的开放问题

> **本节已并入 [decisions.md](decisions.md)**：以下 8 项对应 **D1–D8**（含推荐默认与备选代价），另新增 **D9–D13**（圆角/时长取代、B7 拆分、`--probe-duplication` 进 B1、证据命名、材质口径）。**不允许"待定"进入 B1。**

1. 展开方向默认**向下**？（可选向右）
2. 网格容量默认 **3×3** 还是 4×4？
3. 要不要**镜像真实文件夹**模式（能把桌面上的 `游戏` 文件夹直接变成一个程序文件夹）？
4. 要不要**开机自启**（默认关）？
5. 界面图标下是否显示名称（Mac 显示名称；纯图标更简洁）？
6. 托盘 + 设置窗口需要多复杂（仅开关项 vs 完整设置面板）？
7. 是否需要**多套外观**（每个文件夹不同主题/容量）？
8. 数据目录默认放在 `%APPDATA%\MacFolder\folders\`（隐藏、不占桌面），还是 `桌面\.macfolder\`（可见、方便直接丢文件）？

---

## 附录 A · 开源项目调研结果（2026-10-11 实测）

| 项目 | ★ | 许可证 | 技术栈 | 匹配度 | 结论 |
|---|---|---|---|---|---|
| `DeskRipple/deskripple` | 13 | **无源码（仅二进制）** | 未公开 | ★★★★★ 桌面图标沉于窗口之下 + 悬停/点击展开网格 + 5 种展开样式 | 只能当**行为标杆**，不可复用 |
| `ivintr/ShortcutGrouper` | 0 | **MIT** | C++ / Direct2D / COM 外壳扩展 / CMake / MSIX | ★★★★★ 桌面文件夹挂件、拖入加入、点击展开、托盘、亚克力 | **唯一可合法 fork 的近似实现**（本方案未采用，但可作参考实现阅读） |
| `Tianyu199509/DeskBox` | 6653 | GPL-3.0 | C# / WinUI 3 | ★★★ 成熟桌面整理器（本机留有配置与失效自启项） | GPL 传染 + 作者暂不收外部 PR；**只读其架构文档借鉴思路** |
| `Yuch3nE/luciddesk` | 11 | MIT | Rust | ★★★ 桌面/文件夹面板 + Everything + Agent CLI | 本机无 Rust 工具链 |
| `jensroth-git/WinLaunch` | 291 | MIT | C# | ★★ 全屏 Launchpad（非桌面文件夹） | 停更（2024-06） |
| `cairoshell/cairoshell` | 3386 | Apache-2.0 | C# | ★★ 整套桌面环境 | 定位不同、工程量过大 |
| `CrankZ/qi-launch` | 18 | **无许可证** | Rust + Tauri | ★★★ Win/macOS 启动台 | **禁止复用** |
| `YusufEren97/FoldRa` | 7 | **无许可证**（README 挂 MIT 徽章但无 LICENSE 文件） | C# / .NET Framework 4.8 | ★★★★ 桌面文件夹挂件 | **禁止复用**；2025-12 停更 |
| `SrQubit-dev/TapTiles` | 1 | GPL-3.0 | Python | ★ | 无发布版，排除 |

> 合规红线：**只借鉴"思路/行为"**（不受版权保护），**不复制任何代码**；MIT 项目若要复用必须保留版权与许可声明。

## 附录 B · 先例阅读清单（只看思路）

- DeskBox 架构文档：`docs/architecture/[重要勿删]widget_zorder_lifecycle.md`、`[重要勿删]file_drag_stack_contract.md`、`drop_on_shortcut_open.md`、`file-drag-explorer-move-reclaim-20260929.md`（GPL 项目，**仅读不复用代码**）
- ShortcutGrouper：`README.md`（交互与安装形态）、`CMakeLists.txt`（工程组织）、`src/`（Direct2D 渲染与外壳扩展做法）
- Microsoft 官方文档：`IShellItemImageFactory`、`IShellLinkW`、`IDropTarget`/`IDataObject`、Direct2D/DirectWrite、DirectComposition、DWM backdrop、`SetProcessDpiAwarenessContext`、`SHQueryUserNotificationState`

## 附录 C · 禁止事项（编码阶段的硬约束）

1. 不注入真实鼠标/键盘输入到桌面或他人窗口（不用 `SendInput`/`mouse_event`/`SetCursorPos`；不使用全局钩子）；
2. 不 `SetWindowPos` 他人窗口、不 hook 其他进程；
3. 不在未获同意时写自启动项 / 改系统设置 / 装驱动；
4. 不复制 GPL / 无许可证项目的任何代码；
5. 不在用户桌面上运行会打扰使用的前台实验（探针须小尺寸、自动退出、有日志）。

## 附录 D · 术语

| 术语 | 含义 |
|---|---|
| 程序文件夹 | 本项目的核心对象：桌面上的图标 + 展开后的快捷方式网格 |
| 微预览 | 收起态图标内部显示的 3×3 小图标 |
| 数据源模式 | `owned`（程序自管目录）/ `mirror`（镜像真实文件夹） |
| L1/L2/L3 | 桌面层 Z 序的三级实现方案（见 §6.1） |
