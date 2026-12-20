# MacFolder — Agent Guide

Win32 桌面文件夹（C++20 / MSVC / CMake+Ninja）。真相文档在 `README.md`、`docs/decisions-v3.md`、`docs/known-issues.md`、`docs/MacFolder-工作流程与批次计划-v8.md`；本文件只放 Agent 每次都要用到的入口。

## 构建与检查（优先用这些命令）

- 增量构建：`tools\build-b1.cmd Release` → 产物 `build\bin\MacFolder.exe`
- 瘦身构建（发布用，不含探针）：`tools\build-b1.cmd slim` → `build-slim\bin\MacFolder.exe`
- 一键检查：`pwsh -NoProfile -File tools\agent\check.ps1`（增量构建 + 冒烟门禁 `--test-config`、`--test-layout`；`-SkipBuild` 只跑门禁；`-Tests '--test-x'` 自定义）
- DSH 内等价入口：`verify_project` 工具（`repoRoot=C:\Users\19155\Desktop\MacFolder`，`mode=quick|full`，命令定义在 `.dsh/verify.json`）——改完代码、说“完成”之前调用它
- 基线回归（每批开工前）：`pwsh -NoProfile -File tools\regression.ps1 -Batch B1`
- 打包：`powershell -ExecutionPolicy Bypass -File tools\package.ps1`（只打 `build-slim\`，不要拿带探针的构建发布）

## 测试门禁

- 门禁是 exe 内建的 `--test-*` 开关（config / layout / widget / render / settings / undo / expand / drop / launch / material / capture / crash / crashdump / app …），通过 = 退出码 0。
- 只跑与改动相关的门禁；交付前至少一条相关门禁 + 构建通过。不要用 `--test-crash` 之类的破坏性探针当日常检查。
- 证据与复检脚本在 `tools/recheck/`、`docs/evidence/`；负向证明脚本（工装本身能报红）不可省略。

## 目录地图

- `src/ui/` 窗口与渲染（`FolderWindow.*`）· `src/config/` 配置 · `src/app/` 应用层 · `src/b5/` 拖放 · `src/probe/` 探针 · `src/main.cpp` 入口
- `tools/` 构建/回归/证据脚本 · `tools/agent/` Agent 检查入口 · `docs/` 设计与验收 · `build/`、`build-slim/`、`dist/` 是生成物，不手改

## 硬约束（详见 README）

1. 不向桌面或他人窗口注入真实鼠标/键盘（不用 SetInput/mouse_event/SetCursorPos/全局钩子）
2. 不动他人窗口（不 SetWindowPos 他人窗口、不 hook 其他进程）
3. 未经同意不写自启动、不改系统设置
4. 不复制 GPL / 无许可证代码
5. 批处理 `.cmd` 保持 ASCII + CRLF；不要用 `if errorlevel N`（用捕获后的 `%errorlevel%` 字符串比较）
6. 不熟悉的模块先读 `docs/known-issues.md` 对应 KI 再动手；工作区里可能同时有其他人的未提交改动，只提交自己的文件
