#requires -Version 7.0
# 基线回归：每批开工前先跑一次，证明上一批的结论仍然成立（批次计划 v2 · B.3 第 0 步）
# 用法：pwsh -NoProfile -File tools/regression.ps1 [-Batch R0]
# 退出码：0 = 全部通过（SKIP 不算失败）；2 = 有失败项
param([string]$Batch = 'BASE')

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path $PSScriptRoot -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\{0}-regression-{1}.log" -f $Batch, $stamp)

$psCmd = (Get-Command pwsh -ErrorAction SilentlyContinue)
$ps = if ($psCmd) { $psCmd.Source } else { Join-Path $PSHOME 'pwsh.exe' }

$tmp = Join-Path $env:TEMP ('mf-regression-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $tmp -Force | Out-Null

$checks = @(
  @{ name = 'env-check';       script = (Join-Path $PSScriptRoot 'env-check.ps1');            optional = $false },
  @{ name = 'selftest-v2-门禁'; script = (Join-Path $root 'design\selftest-v2.ps1');           optional = $false }
)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

Emit (('# 证据: {0}-regression') -f $Batch)
Emit ("命令: pwsh -NoProfile -File tools/regression.ps1 -Batch {0}" -f $Batch)
Emit ("环境: PowerShell {0} / 临时目录 {1}" -f $PSVersionTable.PSVersion, $tmp)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

$bad = 0
foreach ($c in $checks) {
  if (-not (Test-Path -LiteralPath $c.script)) {
    if ($c.optional) {
      Emit ("SKIP {0,-16} 脚本尚未产出（后续批次提供）: {1}" -f $c.name, $c.script)
    } else {
      $bad++
      Emit ("FAIL {0,-16} 脚本不存在: {1}" -f $c.name, $c.script)
    }
    continue
  }
  # SEC-04（P2）：-ArgumentList 以空格拼接，路径含空格会被拆成多个参数 → 子脚本静默失败。
  #   2026-10-12 实测：项目根 'C:\Users\19155\Desktop\MacFolder' 无空格故未暴露；含空格路径下子进程 exit=64。
  #   修法：给 -File 的脚本路径显式加双引号（Start-Process 不做引号转义，必须自己加）。
  #   注：不走管道收 stdout —— 本机 ACP=936，原生程序 stdout 走管道会按 GBK 解码成乱码（实测教训）；
  #       仍用 -RedirectStandardOutput/-RedirectStandardError 让原始字节落盘，再按 UTF-8 读回。
  $o = Join-Path $tmp ($c.name + '.out.txt')
  $e = Join-Path $tmp ($c.name + '.err.txt')
  $p = Start-Process -FilePath $ps -ArgumentList @('-NoProfile', '-File', ('"' + $c.script + '"')) -Wait -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $code = $p.ExitCode
  if ($code -ne 0) { $bad++ }
  Emit ("{0} {1,-16} exit={2}" -f ($(if ($code -eq 0) { 'OK  ' } else { 'FAIL' })), $c.name, $code)
  if (Test-Path -LiteralPath $o) {
    Get-Content -LiteralPath $o -Tail 10 | ForEach-Object { Emit ('    | ' + $_) }
  }
  if (Test-Path -LiteralPath $e) {
    $errLines = @(Get-Content -LiteralPath $e -ErrorAction SilentlyContinue)
    if ($errLines.Count -gt 0) { Emit ('    [stderr] ' + $errLines[0]) }
  }
}

Emit '--- 原始输出结束 ---'
Emit ("结论: {0}（检查项 {1}，失败 {2}）" -f ($(if ($bad -eq 0) { 'pass' } else { 'fail' })), $checks.Count, $bad)
Emit ("允许差异区域: 无（本脚本只判退出码）")

$dir = Split-Path $logPath -Parent
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $logPath)

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($bad -gt 0) { exit 2 }
exit 0
