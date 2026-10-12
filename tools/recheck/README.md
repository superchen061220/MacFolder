# tools/recheck · B1 复检夹具（独立于产品构建与门禁）

## 这是什么

2026-10-12 对 B1（首批工作）做**独立复检**时用的夹具与运行脚本。
`docs/evidence/B1-RECHECK-defects-*.log` / `B1-RECHECK-fixes-*.log` 的全部实测数据
都出自这里 —— **没有这批源码，那两份证据就不可复现**，所以按 D.2「证据可复现」要求归档进仓库。

## 为什么不并进产品构建

这些夹具**刻意 `#include` 仓库的真实源文件**（例如 `test-hdr.cpp` 直接
`#include "probe/DxgiCapture.cpp"`，以便调用其匿名命名空间里的 `ReadPixel`）——
测的是**真实编译产物里的那段代码**，不是另抄一份逻辑（另抄一份证明不了任何事）。
它们不是产品，也不该进 `add_executable(MacFolder)`。

## 用法

```bat
:: ① 独立重建产品（全新 build 目录，不碰仓库 build\）
cmd /c tools\recheck\build-recheck.cmd            :: 产物 %TEMP%\mf-recheck\build\bin\MacFolder.exe

:: ② 构建夹具
cmd /c tools\recheck\build-tests.cmd              :: 产物 %TEMP%\mf-recheck\build-tests\bin\test-*.exe

:: ③ 按需跑各夹具（全部只读 / 程序内驱动 / 不注入键鼠）
%TEMP%\mf-recheck\build-tests\bin\test-threadexit.exe   :: 证明「全局 std::thread 不 join → 退出码 0xC0000409」
%TEMP%\mf-recheck\build-tests\bin\test-hdr.exe          :: 证明「HDR 分支 R/B 通道」
%TEMP%\mf-recheck\build-tests\bin\test-mount.exe        :: 证明「挂载到桌面层会搬走窗口」
%TEMP%\mf-recheck\build-tests\bin\test-config.exe       :: 配置层对抗性输入（写到真实 %APPDATA%，跑完自行还原）
%TEMP%\mf-recheck\build-tests\bin\test-pixel.exe        :: 分层窗口可见性判据（品红 A/B，含置顶对照）
```

> ⚠ 只有 `test-config.exe` 会写真实的 `%APPDATA%\MacFolder\folders.json`，
> 它开头会覆盖、结束会覆盖 —— 跑之前请自行备份。

## 与产品门禁的关系

这些夹具**不进** `tools/regression.ps1`，也不替代门禁 0。
它们是"对归档结论做独立复核"用的证据工具；门禁脚本自身的可反证性由
`prove-gate-can-fail.ps1` / `prove-env-check-can-fail.ps1` 负责。

## 已知边界

* 部分夹具会在屏幕上短暂开窗（与产品探针同一纪律：小尺寸、短寿命、不注入输入）。
* `test-pixel.exe` 的品红判据对本机 HDR 桌面有效；换机器/换显示器需重标定。
* 证据文件与时间戳绑定，重跑数字会变 —— 复核看**结论**是否一致，不逐字节比数字。
