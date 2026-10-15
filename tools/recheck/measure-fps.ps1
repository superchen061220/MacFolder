#requires -Version 7.0
# 帧率采样：跑 N 轮真实启动，从产品日志里取「动画结束 kind=1 frames=N」（展开动画的帧数），
# 并同时取帧时/帧间隔统计（若日志有）。用于**优化前后对比**，不注入任何输入。
#
# 用法：pwsh -NoProfile -File tools/recheck/measure-fps.ps1 [-Runs 3]
param([int]$Runs = 3)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$logDir = Join-Path $env:APPDATA 'MacFolder'
$today = Join-Path $logDir ('MacFolder-{0}.log' -f (Get-Date -Format 'yyyyMMdd'))

$frames = @()
$ms = @()
for ($i = 1; $i -le $Runs; $i++) {
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 500
  $start = 0
  if (Test-Path $today) { $start = (Get-Item $today).Length }
  $p = Start-Process $exe -ArgumentList '--trial' -WorkingDirectory $root -PassThru
  Start-Sleep -Seconds 3
  if (-not $p.HasExited) { try { $p.Kill($true) } catch {} }
  Start-Sleep -Milliseconds 400
  # ⚠ 共享读打开：产品进程可能仍持有日志句柄（AGENTS.md 实测教训）
  $txt = ''
  for ($k = 0; $k -lt 20; $k++) {
    try {
      $fs = [IO.File]::Open($today, 'Open', 'Read', 'ReadWrite')
      $fs.Seek($start, 'Begin') | Out-Null
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $txt = $sr.ReadToEnd(); $sr.Close(); $fs.Close(); break
    } catch { Start-Sleep -Milliseconds 100 }
  }
  # 展开动画：kind=1；取「动画结束 … frames=N」与其前一行的时间戳算时长
  $m = [regex]::Matches($txt, 'FolderWindow: 动画结束 kind=1 frames=(\d+)')
  if ($m.Count -gt 0) {
    $n = [int]$m[$m.Count - 1].Groups[1].Value
    $frames += $n
    Write-Output ("  轮 {0}: 展开动画 frames={1}" -f $i, $n)
  } else {
    Write-Output ("  轮 {0}: 未采到展开动画（跳过）" -f $i)
  }
}
if ($frames.Count -gt 0) {
  $avg = ($frames | Measure-Object -Average).Average
  Write-Output ("展开动画帧数: {0} 轮 = [{1}]  平均={2:N1}" -f $frames.Count, ($frames -join ','), $avg)
  Write-Output ("  预期上限（300ms / 60Hz）≈ 18 帧；达成率={0:P0}" -f ($avg / 18.0))
} else {
  Write-Output '未采到任何展开动画帧数'
}
