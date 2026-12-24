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

## 源码阅读 Token 对照

使用 tiktoken 0.14.0 的 o200k_base 编码，读取 Git 快照，统一换行为 LF，去除 UTF-8 BOM。下表是 [52 个定位样本](LEAN-tokens-20261224.csv) 的平均值，单位为 Token。整文件和局部窗口是两种阅读方式，均不计对话、工具、推理和缓存。

| 版本 | 整个目标文件 | 命中附近最多 31 行 | 全部 src 下 .cpp 和 .h 总量 |
|---|---:|---:|---:|
| 重构前 69eed25 | 55,587.7 | 573.3 | 664,453 |
| 拆分后 d990568 | 4,872.9 | 564.6 | 670,067 |
| 合并后 6a0cc19 | 6,172.6 | 564.5 | 669,505 |

按整文件读取，合并版比重构前少 88.9%，比拆分版多 26.7%。按局部窗口读取，合并版比重构前少约 1.5%，与拆分版几乎相同。源码总量比重构前多约 0.8%。不能把整文件差异当作实际会话或账单节省。日常修改优先按符号定位，再读必要上下文。

| 模块 | 样本数 | 重构前整文件 | 拆分后整文件 | 合并后整文件 |
|---|---:|---:|---:|---:|
| FolderWindow | 11 | 51,559 | 5,227 | 6,266 |
| Renderer | 10 | 62,423 | 5,105 | 5,919 |
| ProbeWidget | 11 | 107,909 | 8,845 | 9,596 |
| ProbeRender | 10 | 32,191 | 3,103 | 5,253 |
| ProbeB5 | 10 | 19,027 | 1,652 | 3,479 |

选样以拆分版五个目录的 53 个 .cpp 为基准。每个文件从靠近中点的位置选一行，要求去除首尾空白后至少 20 个字符、非注释和预处理行，并在三个版本的对应模块中各唯一出现。重构前查同名入口文件，窗口另含 FolderWindow.h。SubmitSurface.cpp 缺少共同定位行，未计入。每个样本权重相同，可能多次命中同一大文件。局部窗口尽量取前后各 15 行，靠近文件边界时向另一侧补齐。该方法不模拟真实任务频率和跨文件依赖。

复测需在仓库根目录使用已安装 tiktoken 0.14.0 的 Python 环境，并保留三个版本的 Git 历史。命令将样本写入临时目录，汇总输出至标准错误。

~~~powershell
py tools/agent/measure-tokens.py 69eed25 d990568 6a0cc19 > "$env:TEMP/MacFolder-tokens.csv"
~~~
