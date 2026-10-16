#requires -Version 7.0
# 门禁 #1 的「warning 计数」条款 —— 常驻、可重跑（KI-176 · D56）
#
# 起因（D55 独立复检实测，known-issues §49 KI-176）：
#   门禁 #1 的原文是「Release 零错误，**/W4 无新增警告**」，但**没有任何常驻工具在核对后半句**。
#   最后一份"全量重建 0 warning"证据停在 2026-10-13 的 B2′ 复检；此后产品与探针累积了
#   **19 条 warning**（产品代码 4 条，归因 dd109df）而无人发现。
#   为什么藏得住：**增量构建不会为未改动的 TU 重印 warning** —— 只有全清重建才看得见。
#
# 本脚本做三件事：① 杀残留进程（否则 clean 会因 exe 被占用而 exit=1，见 KI-180）；
#   ② 全清重建（或 -NoClean 增量）；③ 逐条列出 `warning C####` 并按文件归并，有则 exit=9。
#
# 用法：
#   pwsh -NoProfile -File tools/recheck/verify-build-warnings.ps1            # 全清重建（发布/复检口径）
#   pwsh -NoProfile -File tools/recheck/verify-build-warnings.ps1 -NoClean   # 增量（改完一处快速自检）
# 退出码：0 = 0 warning / 0 error；9 = 有 warning；6 = 构建失败
param(
  [switch]$NoClean
)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D56-build-warnings-{0}.log" -f $stamp)
$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$ninja = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$exePath = Join-Path $root 'build\bin\MacFolder.exe'

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Read-TextShared([string]$p) {
  for ($i = 0; $i -lt 30; $i++) {
    try {
      if (-not (Test-Path -LiteralPath $p)) { return '' }
      $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close(); return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}
function Kill-App {
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
}

Emit ("=== 门禁 #1 warning 计数（KI-176） at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("模式 = {0}" -f $(if ($NoClean) { '增量（-NoClean）' } else { '全清重建' }))
Emit ''

if (-not $NoClean) {
  Kill-App   # ⚠ 必须：否则 clean 的 remove(bin/MacFolder.exe) 会 Access is denied（KI-180）
  $o = Join-Path $env:TEMP 'd56-clean.out.txt'; $e = Join-Path $env:TEMP 'd56-clean.err.txt'
  $p = Start-Process -FilePath $ninja -ArgumentList @('-C', (Join-Path $root 'build'), '-t', 'clean') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(300)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 200 }
  $cleaned = (Read-TextShared $o).Trim()
  Emit ("ninja -t clean: exit={0}  {1}" -f $p.ExitCode, $cleaned)
  $cerr = (Read-TextShared $e).Trim()
  if ($cerr.Length -gt 0) { Emit ('  stderr: ' + $cerr) }
  Emit ''
}

Kill-App
$bo = Join-Path $env:TEMP 'd56-build.out.txt'; $be = Join-Path $env:TEMP 'd56-build.err.txt'
$b = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') -WorkingDirectory $root -PassThru `
      -RedirectStandardOutput $bo -RedirectStandardError $be -NoNewWindow
$dl = (Get-Date).AddSeconds(1200)
while (-not $b.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
$out = Read-TextShared $bo
$tail = @($out -split "`r?`n" | Where-Object { $_.Trim().Length -gt 0 } | Select-Object -Last 4)
Emit ("build: exit={0}  {1}" -f $b.ExitCode, ($tail -join ' / '))
# 编译步数（全清口径下应≈目标数；增量下少）
Emit ("编译/链接步数 = {0}" -f @(($out -split "`r?`n") | Where-Object { $_ -match '^\[\d+/\d+\]' }).Count)
Emit ''

# 逐条 warning（只取 ASCII 锚点，避开 cl.exe 中文消息按 GBK 落盘、读回时乱码的问题）
$warn = [regex]::Matches($out, '([A-Za-z0-9_\\/\.\-]+\((\d+)\)): (warning C\d+)')
$errs = [regex]::Matches($out, ': error C\d+')
Emit ("warning 行 = {0} · error 行 = {1}" -f $warn.Count, $errs.Count)
if ($warn.Count -gt 0) {
  Emit ''
  Emit '--- 按文件/代码归并 ---'
  $warn | ForEach-Object { ($_.Groups[1].Value -replace '^.*\\src\\', 'src\') + '  ' + $_.Groups[3].Value } |
    Group-Object | Sort-Object Name | ForEach-Object { Emit ("  {0,3} x  {1}" -f $_.Count, $_.Name) }
}
Emit ''
Emit ("exe = {0}" -f $(if (Test-Path -LiteralPath $exePath) { (Get-FileHash -LiteralPath $exePath -Algorithm SHA256).Hash.Substring(0, 12) } else { '<缺失>' }))

$verdict = 'PASS（0 warning / 0 error）'
$code = 0
if ($errs.Count -gt 0 -or $b.ExitCode -ne 0) { $verdict = 'FAIL（构建失败或存在 error）'; $code = 6 }
elseif ($warn.Count -gt 0) { $verdict = "FAIL（存在 $($warn.Count) 条 warning）"; $code = 9 }
Emit ("=== RESULT: {0} ===" -f $verdict)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $code
