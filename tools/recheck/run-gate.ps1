#requires -Version 7.0
# 通用门禁运行器 —— 本文档轮（展开缩放动画）开工前的基线固化与后续复跑共用。
#
# 为什么单独抽一支（而不是每次内联命令）：
#   照 AGENTS.md 实测教训 —— GUI 子系统 exe 的直接管道输出会按控制台代码页(936)解码，
#   必须 Start-Process + RedirectStandardOutput（原始字节落盘）再按 UTF-8 读回。
#   本项目既有脚本（b4k-gate-proof.ps1 / bench.ps1）全部遵循此纪律，本脚本沿用同一实现。
#
# 用法：pwsh -NoProfile -File tools/recheck/run-gate.ps1 [-Tag baseline]
# 退出码：0 = 全部门禁绿；2 = 有门禁报红
# ⚠ param() 必须是脚本里的**第一条语句**（实测教训：放在 $ErrorActionPreference 之后
#   会报 ParserError「"(" 后应为表达式」—— PS 要求 param 出现在任何可执行语句之前，
#   注释不算语句，所以它前面可以有注释但不能有赋值。）
param()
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
$gates = @(
  @{ Name = 'test-widget'; Arg = { param($d) @(('--test-widget=' + $d)) }; Report = 'widget-report.txt' },
  @{ Name = 'test-render'; Arg = { param($d) @(('--test-render=' + $d)) }; Report = 'render-report.txt' },
  @{ Name = 'test-layout'; Arg = { param($d) @(('--test-layout=' + $d)) }; Report = 'layout-report.txt' },
  # ---- B5（2026-10-17）验收：拖放与排序 ----
  @{ Name = 'b5-test-drop'; Arg = { param($d) @(('--test-drop=' + $d)) }; Report = 'b5-drop-report.txt' },
  @{ Name = 'b5-test-undo'; Arg = { param($d) @(('--test-undo=' + $d)) }; Report = 'b5-undo-report.txt' },
  # 门禁 0：同一套夹具在**故意破坏**下必须报红（对照组在上，实验组在此）
  @{ Name = 'b5-test-drop-break'; Arg = { param($d) @(('--test-drop-break=' + $d)) }; Report = 'b5-drop-report.txt'; ExpectRed = $true },
  @{ Name = 'b5-test-undo-break'; Arg = { param($d) @(('--test-undo-break=' + $d)) }; Report = 'b5-undo-report.txt'; ExpectRed = $true },
  # ---- D77（2026-10-25）：桌面宿主快照背板（不读屏、不设 WDA）----
  #   正常组：背板非黑 / 背板进了着色器 / 色散在跑 / 无背板对照组≈0
  #   门禁 0：故意不把背板喂给着色器 ⇒ 中间两条必须红（双向证明，防假绿）
  @{ Name = 'probe-glass-snapshot'; Arg = { param($d) @(('--probe-glass-snapshot=' + $d)) }; Report = 'glass-snapshot-report.txt' },
  @{ Name = 'probe-glass-snapshot-break'; Arg = { param($d) @(('--probe-glass-snapshot-break=' + $d)) }; Report = 'glass-snapshot-report.txt'; ExpectRed = $true }
)

Emit ("=== MacFolder gate run: tag={0} at {1} ===" -f $tag, (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe = {0}" -f $exePath)
Emit ("exe sha256 = {0}" -f (Get-FileHash -LiteralPath $exePath -Algorithm SHA256).Hash)
Emit ''

$anyFail = $false
foreach ($g in $gates) {
  $d = Join-Path $env:TEMP ('mf-gate-' + $tag + '-' + $g.Name)
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null

  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400

  $argv = & $g.Arg $d
  $r = Run-Capture $exePath $argv ($tag + '-' + $g.Name) $root

  $rep = Join-Path $d $g.Report
  $text = if (Test-Path -LiteralPath $rep) { [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8) } else { '' }
  # 只统计"非自证 FAIL"（自证行是刻意错的负向用例，必须红）
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  $checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
  $failN  = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }

  # ---- 门禁 0（B5）：ExpectRed 的条目**必须红**，红了才算通过 ----
  #   为什么并入同一支：否则"这一套夹具会不会红"要靠另一个人记住去跑，
  #   而本轮已经出现过"夹具自证口径写反、看起来全绿"的情况（--test-undo 第一版）。
  $bad = ($r.Code -ne 0) -or ($fails.Count -gt 0)
  if ($g.ContainsKey('ExpectRed') -and $g.ExpectRed) {
    if (-not $bad) { $anyFail = $true; $mark = 'FALSE-GREEN(应当报红却报绿)' }
    else { $mark = 'RED-AS-EXPECTED(门禁 0 通过)' }
  } else {
    if ($bad) { $anyFail = $true }
    $mark = if ($bad) { 'RED' } else { 'OK' }
  }

  Emit ("--- {0}: exit={1} checks={2} fail={3} 非自证FAIL行={4} [{5}]" -f `
        $g.Name, $r.Code, $checks, $failN, $fails.Count, $mark)
  if ($fails.Count -gt 0) { foreach ($f in $fails) { Emit ('    ' + $f) } }
  if ($r.Err.Trim().Length -gt 0) { Emit ('    stderr: ' + $r.Err.Trim()) }
}

Emit ''
$verdict = 'ALL GREEN'
if ($anyFail) { $verdict = 'RED (有门禁报红)' }
Emit ("=== RESULT: {0} ===" -f $verdict)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($anyFail) { 2 } else { 0 })
