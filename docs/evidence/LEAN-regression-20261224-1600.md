# 源码合并与归档回归（2026-12-24）

5 个职责目录由 65 个文件合为 48 个。窗口、渲染及三组探针继续独立编译。测试在同一台 Windows 主机上执行。

| 检查 | 结果 |
|---|---|
| B1 基线 | [2 项通过](B1-regression-20261224-1557.log) |
| Release、slim、旧复检副本 | 从空构建目录编译链接成功 |
| config、layout、check-build-modes.ps1 | 通过。slim 拒绝探针，退出码 2 |
| render、drop、undo、widget | 合并前后分别为 192、71、60、324 项，均无失败 |
| settings、material | 合并后 95、39 项通过 |
| 固定截图 | render 26 张和 widget 53 张按相对文件名比对 SHA-256，全部相同 |
| 实时帧 | collapse-p 和 expandframe 序列合计 42 → 39 帧。按实际时钟采样，以 widget 的节奏和连续性断言为准 |
| 故意破坏 render、drop、undo | 分别检出 15、1、1 项失败，退出码均为 2 |
| [历史索引](archive/index.csv) | 484 条原路径，422 个唯一条目。全量还原后逐条核对原文件 SHA-256 通过 |

复测时在仓库根目录执行下面的命令。截图输出放在临时目录，保留合并前后的两组目录即可复核。每支正向门禁预期退出码为 0，负向门禁预期为 2。

~~~powershell
tools\build-b1.cmd Release
tools\build-b1.cmd slim
pwsh -NoProfile -File tools/agent/check.ps1 -SkipBuild
pwsh -NoProfile -File tools/recheck/check-build-modes.ps1
$out = Join-Path $env:TEMP ("MacFolder-check-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $out | Out-Null
foreach ($gate in 'render','drop','undo','widget','settings','material') {
    $p = Start-Process build/bin/MacFolder.exe -Wait -PassThru -ArgumentList "`"--test-$gate=$out/$gate`""
    if ($p.ExitCode -ne 0) { throw $gate }
}
foreach ($gate in 'render','drop','undo') {
    $p = Start-Process build/bin/MacFolder.exe -Wait -PassThru -ArgumentList "`"--test-$gate=$out/$gate-break`" --test-$gate-break"
    if ($p.ExitCode -ne 2) { throw $gate }
}
./tools/agent/read-evidence.ps1
~~~

归档 ZIP 的 SHA-256 为 66E8B99F072740391C3AE81FF25C327FA64E3C3F4E7B4A99088BAD4DE4BD4B88。
