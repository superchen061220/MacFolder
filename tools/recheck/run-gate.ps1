#requires -Version 7.0
# 通用门禁运行器 —— 本文档轮（展开缩放动画）开工前的基线固化与后续复跑共用。
#
# 为什么单独抽一支（而不是每次内联命令）：
#   照 AGENTS.md 实测教训 —— GUI 子系统 exe 的直接管道输出会按控制台代码页(936)解码，
#   必须 Start-Process + RedirectStandardOutput（原始字节落盘）再按 UTF-8 读回。
#   本项目既有脚本（b4k-gate-proof.ps1 / bench.ps1）全部遵循此纪律，本脚本沿用同一实现。
#
# 用法：pwsh -NoProfile -File tools/recheck/run-gate.ps1 [-Only test-layout,test-config]（在 pwsh 中调用）
# 退出码：0 = 全部门禁绿；2 = 有门禁报红
# ⚠ param() 必须是脚本里的**第一条语句**（实测教训：放在 $ErrorActionPreference 之后
#   会报 ParserError「"(" 后应为表达式」—— PS 要求 param 出现在任何可执行语句之前，
#   注释不算语句，所以它前面可以有注释但不能有赋值。）
param([string[]]$Only = @())
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$tag = if ($env:MF_GATE_TAG) { $env:MF_GATE_TAG } else { 'gate' }

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exePath = Join-Path $root 'build\bin\MacFolder.exe'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\ANIM-scale-gate-{0}-{1}.log" -f $tag, $stamp)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

function Read-TextShared([string]$p) {
  # ⚠ 实测教训：进程已 HasExited 但重定向文件句柄可能尚未完全释放，
  #   直接 ReadAllText 会偶发 "being used by another process"（首次跑就遇到）。
  #   这里短重试 + Share 打开，避免把"文件还占着"误报成"门禁结果读不到"。
  for ($i = 0; $i -lt 20; $i++) {
    try {
      if (-not (Test-Path -LiteralPath $p)) { return '' }
      $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
      return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}

function Run-Capture([string]$exe, [string[]]$argv, [string]$t, [string]$wd) {
  $o = Join-Path $env:TEMP ($t + '.out.txt')
  $e = Join-Path $env:TEMP ($t + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode; Out = (Read-TextShared $o); Err = (Read-TextShared $e) }
}

# 每个门禁 = 名称 + 参数生成器（输出目录每次新建，保证无陈旧产物）
#   Expect = 断言条数，**必须与探针实际 checks 相等**，不等即红。
#   2026-10-30（A2）：此前该数组只有 11 支里的 5 支（外加两支 glass-snapshot），
#   config / app / crash / settings / material / capture 完全没有一键入口，只能手工跑，
#   而 README 一直按"11 支 915 项全绿"宣称 —— 等于用"记得去跑"当作覆盖。现在补齐，
#   并给每支钉死条数：某支被跳过、或某条断言被顺手删掉，这里立刻报红。
$gates = @(
  #   2026-12-21（补充审计 X-01~X-03）：widget 319 → 324（拖动基准 + DPI 锚点 + 取消拖动释放捕获）
  @{ Name = 'test-widget';   Arg = { param($d) @(('--test-widget=' + $d)) };   Report = 'widget-report.txt';    Expect = 362 },
  @{ Name = 'test-render';   Arg = { param($d) @(('--test-render=' + $d)) };   Report = 'render-report.txt';    Expect = 249 },
  @{ Name = 'test-layout';   Arg = { param($d) @(('--test-layout=' + $d)) };   Report = 'layout-report.txt';    Expect = 92 },
  # ---- B5（2026-10-17）验收：拖放与排序 ----
  #   2026-11-01（§95）：drop 38 → 42（跨页插入位 / 格号→下标 四条断言）
  #   N-03 ~ N-05：drop 42 → 49（撤销保留新条目、退出收齐复制结果、完成消息主动唤醒）
  #   N-06：按添加顺序恢复本次运行内的新拖入项，验证撤销和落盘
  @{ Name = 'b5-test-drop';  Arg = { param($d) @(('--test-drop=' + $d)) };     Report = 'b5-drop-report.txt';   Expect = 91 },
  #   2026-12-21（补充审计 X-04）：undo 29 → 36（占用路径不还原别名条目 + 重试恢复旧内容）
  #   2026-12-22（补充审计 X-06）：undo 36 → 40（复制路径返回值如实 + 剪贴板内容核对）
  #   N-01 / N-02：undo 40 → 50（备份占用重试、退出保护、配置写入失败回滚）
  #   N-08：复制路径用内存剪贴板，覆盖占用、写入失败和成功，断言总数不变
  @{ Name = 'b5-test-undo';  Arg = { param($d) @(('--test-undo=' + $d)) };     Report = 'b5-undo-report.txt';   Expect = 62 },
  # ---- B6 / B6b（2026-10-21）：配置 · 应用层 · 强杀零丢失 · 设置面板 ----
  #   注：test-crash 测的是 A5「强杀 16 次后配置零丢失」，**不是**崩溃转储（那条仍缺）。
  @{ Name = 'test-config';   Arg = { param($d) @(('--test-config=' + $d)) };   Report = 'B6-test-config.md';    Expect = 85 },
  #   2026-11-01（§98.7/§98.10）：app 57 → 64（热键严格解析 3 + 命令行分词 3 + 图标资源 1，A13 段）
  #   2026-11-30（§101 / KI-291）：app 64 → 65（单实例服务管道可创建）
  #   2026-12-02（§105 / KI-299）：app 65 → 69（跨模态/vector 扩容后按 id 重新定位 4 条）
  @{ Name = 'test-app';      Arg = { param($d) @(('--test-app=' + $d)) };      Report = 'B6-test-app.md';       Expect = 81 },
  @{ Name = 'test-crash';    Arg = { param($d) @(('--test-crash=' + $d)) };    Report = 'B6-test-crash.md';     Expect = 21 },
  # KI-263（2026-10-30）：崩溃**可观测性** —— 与上面那支无关（`--test-crash` 测强杀后配置不丢，
  #   被 TerminateProcess 杀的进程不走 UnhandledExceptionFilter，结构上测不到 dump）。
  # 第 4 条断言验证崩溃前缓冲日志落盘。
  @{ Name = 'test-crashdump'; Arg = { param($d) @(('--test-crashdump=' + $d)) }; Report = 'crashdump-report.txt'; Expect = 6 },
  #   2026-11-30（§103）：settings 75 → 77（EndDraw 丢弃重建 RT + DPI 变化重设"…"截断）
  #   2026-12-20（P1-7 计数对齐）：settings 77 → 81 —— 12-10 那轮（§105 / KI-299~301：空态虚线框内缩、
  #     Toggle 命中区补下界、RowHints 补 kRowCollapse）给探针加了 4 条断言，但**没同步这里的 Expect**，
  #     于是脚本每次都把 settings 判成 COUNT-MISMATCH（红色），而 README 仍写 77。
  #   2026-12-22（补充审计 X-05）：settings 81 → 90 —— 落盘失败必须回滚内存值（theme / 热键 / 自启
  #     三条回滚 + 面板读数一致 + 后续成功落盘不得把失败值带进磁盘）。
  #   N-07：滑块拖动时跨行、键盘和热键提交独立，失败可回滚
  #   REV-06：失焦保护窗新增 2 条回归断言
  @{ Name = 'test-settings'; Arg = { param($d) @(('--test-settings=' + $d)) }; Report = 'B6b-test-settings.md'; Expect = 119 },
  # ---- B7a（2026-10-22）：CPU 材质链 · 抓帧服务 ----
  @{ Name = 'test-material'; Arg = { param($d) @(('--test-material=' + $d)) }; Report = 'B7a2-test-material.md'; Expect = 39 },
  @{ Name = 'test-capture';  Arg = { param($d) @(('--test-capture=' + $d)) };  Report = 'B7a1-test-capture.md';  Expect = 34 },
  # 门禁 0：同一套夹具在**故意破坏**下必须报红（对照组在上，实验组在此）
  @{ Name = 'b5-test-drop-break'; Arg = { param($d) @(('--test-drop-break=' + $d)) }; Report = 'b5-drop-report.txt'; ExpectRed = $true },
  @{ Name = 'b5-test-undo-break'; Arg = { param($d) @(('--test-undo-break=' + $d)) }; Report = 'b5-undo-report.txt'; ExpectRed = $true },
  # ---- D77（2026-10-25）：桌面宿主快照背板（不读屏、不设 WDA）----
  #   正常组：背板非黑 / 背板进了着色器 / 色散在跑 / 无背板开关色散逐像素一致
  #   门禁 0：仅关闭棋盘色散，必须只有 GS-03 报红
  @{ Name = 'probe-glass-snapshot'; Arg = { param($d) @(('--probe-glass-snapshot=' + $d)) }; Report = 'glass-snapshot-report.txt'; Expect = 4 },
  @{ Name = 'probe-glass-snapshot-break'; Arg = { param($d) @(('--probe-glass-snapshot-break=' + $d)) }; Report = 'glass-snapshot-report.txt'; Target = 'FAIL [GS-03] '; ExpectRed = $true }
)

if ($Only.Count) {
  foreach ($name in $Only) {
    if ($name -notin $gates.Name) { throw "未知门禁 $name" }
  }
  $gates = @($gates | Where-Object { $_.Name -in $Only })
  Emit ("仅运行所选门禁 " + ($Only -join ', '))
}
$runId = [guid]::NewGuid().ToString('N')
Emit ("=== MacFolder gate run: tag={0} at {1} ===" -f $tag, (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe = {0}" -f $exePath)

# ---- A5（2026-10-30）：二进制新鲜度 ----------------------------------------------
#   本脚本只认 build\bin\MacFolder.exe。若源码比它新（还原备份、切分支、改完忘了构建），
#   整套 915 项跑的是**旧代码**，而结论会被当成"当前代码全绿" —— KI-170/171 同族。
#   宁可直接拒绝，也不给出一个看起来绿的旧结果。
if (-not (Test-Path -LiteralPath $exePath)) {
  Write-Output ("[ABORT] exe not found: {0}" -f $exePath)
  Write-Output '        build first: tools\build-b1.cmd'
  exit 3
}
$exeTime = (Get-Item -LiteralPath $exePath).LastWriteTimeUtc
$staleSrc = @(Get-ChildItem -Path (Join-Path $root 'src') -Recurse -File -Include *.cpp,*.h |
              Where-Object { $_.LastWriteTimeUtc -gt $exeTime })
if ($staleSrc.Count -gt 0) {
  Write-Output ("[ABORT] exe is STALE: {0} source file(s) newer than the binary." -f $staleSrc.Count)
  Write-Output '        build first, then re-run the gate (stale binary = stale verdict).'
  $staleSrc | Select-Object -First 8 | ForEach-Object { Write-Output ('        ' + $_.FullName) }
  exit 3
}

Emit ("exe sha256 = {0}" -f (Get-FileHash -LiteralPath $exePath -Algorithm SHA256).Hash)
Emit ''

$anyFail = $false
$totalChecks = 0
foreach ($g in $gates) {
  $d = Join-Path $env:TEMP ('mf-gate-' + $runId + '-' + $g.Name)
  New-Item -ItemType Directory -Path $d -ErrorAction Stop | Out-Null

  $argv = & $g.Arg $d
  $r = Run-Capture $exePath $argv ($runId + '-' + $g.Name) $root

  $rep = Join-Path $d $g.Report
  $text = if (Test-Path -LiteralPath $rep) { [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8) } else { '' }
  # 只统计"非自证 FAIL"（自证行是刻意错的负向用例，必须红）
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  # stdout 是 UTF-16LE（GUI 子系统的 Log 走 WriteFile wchar_t），报告文件才是 UTF-8
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  if (-not $sum.Success) { $sum = [regex]::Matches($r.Out, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1 }
  $checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
  $failN  = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }

  # ---- A2（2026-10-30）：断言条数必须等于 Expect -------------------------------
  #   为什么不能只看 exit code：某支被 if 分支跳过、或有人顺手删掉两条断言，
  #   exit 依然是 0 —— 这正是 KI-121/177 那类"覆盖缺口"的自动发现手段。
  $countNote = ''
  $isExpectRed = $g.ContainsKey('ExpectRed') -and $g.ExpectRed
  if ($g.ContainsKey('Expect') -and -not $isExpectRed) {
    if ($checks -eq '?') {
      $countNote = (' COUNT-MISSING(期望 {0}：报告里没有 checks= 行)' -f $g.Expect)
    } elseif ([int]$checks -ne [int]$g.Expect) {
      $countNote = (' COUNT-MISMATCH(期望 {0}，实际 {1})' -f $g.Expect, $checks)
    } else {
      $totalChecks += [int]$checks
    }
  }

  # ---- 门禁 0（B5）：ExpectRed 的条目**必须红**，红了才算通过 ----
  #   为什么并入同一支：否则"这一套夹具会不会红"要靠另一个人记住去跑，
  #   而本轮已经出现过"夹具自证口径写反、看起来全绿"的情况（--test-undo 第一版）。
  $bad = ($r.Code -ne 0) -or ($fails.Count -gt 0) -or ($countNote -ne '')
  if ($g.ContainsKey('ExpectRed') -and $g.ExpectRed) {
    if (-not $bad) {
      $anyFail = $true; $mark = 'FALSE-GREEN(应当报红却报绿)'
    } elseif ($r.Code -ne 2) {
      # ---- KI-267（2026-10-30）：崩溃也会被当成"门禁 0 通过" ----
      #   实测：本轮改动引入 AV 后，`b5-test-drop-break` 以 0xC0000005 退出，
      #   日志照样打 `RED-AS-EXPECTED(门禁 0 通过)` —— 负向用例把真问题掩盖了。
      #   探针约定"断言报红 = exit 2"；其它非零退出码（崩溃/超时/参数错）一律算问题。
      $anyFail = $true
      $mark = ('RED-BUT-NOT-ASSERTION(退出码 0x{0:X8}，疑似崩溃)' -f [uint32]$r.Code)
    } elseif ($g.ContainsKey('Target') -and ($checks -ne '4' -or $failN -ne '1' -or
              $fails.Count -ne 1 -or -not $fails[0].StartsWith($g.Target))) {
      $anyFail = $true
      $mark = 'WRONG-ASSERTION'
    } else {
      $mark = 'RED-AS-EXPECTED(门禁 0 通过)'
    }
  } else {
    if ($bad) { $anyFail = $true }
    $mark = if ($bad) { 'RED' } else { 'OK' }
  }

  Emit ("--- {0}: exit={1} checks={2} fail={3} 非自证FAIL行={4} [{5}]{6}" -f `
        $g.Name, $r.Code, $checks, $failN, $fails.Count, $mark, $countNote)
  if ($fails.Count -gt 0) { foreach ($f in $fails) { Emit ('    ' + $f) } }
  if ($r.Err.Trim().Length -gt 0) { Emit ('    stderr: ' + $r.Err.Trim()) }
}

Emit ''
$positiveCount = @($gates | Where-Object { -not $_.ExpectRed }).Count
Emit ("总计 checks={0}（{1} 支正例）" -f $totalChecks, $positiveCount)
$verdict = 'ALL GREEN'
if ($anyFail) { $verdict = 'RED (有门禁报红)' }
Emit ("=== RESULT: {0} ===" -f $verdict)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($anyFail) { 2 } else { 0 })
