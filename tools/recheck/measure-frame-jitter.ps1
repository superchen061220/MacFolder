#requires -Version 7.0
# 帧率稳定性 A/B：同一 exe 配置下跑 N 轮真实展开/收起，从产品日志里取
#   「动画结束 …」行的 帧数 / 平均间隔 / **最大间隔**（抖动的主指标）。
#
# 为什么要专测"最大间隔"：平均间隔 8.7ms（≈115fps）已经够，用户报的是"不流畅"
#   —— 不流畅来自**偶发 3 个刷新周期（22~25ms）的空档**，平均值看不见它。
#
# 用法：pwsh -NoProfile -File tools/recheck/measure-frame-jitter.ps1 [-Runs 3] [-Tag base]
param([int]$Runs = 3, [string]$Tag = 'jitter')
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$logDir = Join-Path $env:APPDATA 'MacFolder'
$today = Join-Path $logDir ('MacFolder-{0}.log' -f (Get-Date -Format 'yyyyMMdd'))

$vc = Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue |
      Sort-Object CurrentHorizontalResolution -Descending | Select-Object -First 1
$hz = if ($vc -and $vc.CurrentRefreshRate) { [double]$vc.CurrentRefreshRate } else { 60.0 }

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

# 起始偏移：只读启动之后新增的日志
$start = 0
if (Test-Path $today) { $start = (Get-Item $today).Length }

Emit ("=== 帧率抖动采样 tag={0}（显示 {1}Hz ⇒ 刷新周期 {2:N2}ms）===" -f $Tag, $hz, (1000.0 / $hz))
for ($i = 0; $i -lt $Runs; $i++) {
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  # 裸启动：产品自身会在启动后播放一次展开（D20 默认不收起）；这里靠用户侧重复点击不可用，
  #   改用探针的"真实路径"来驱动展开/收起各一次（与产品同一条 TickAnimation 路径）。
  $d = Join-Path $env:TEMP ('mf-jitter-' + $Tag + '-' + $i)
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  $o = Join-Path $env:TEMP ('jitter-' + $Tag + '-' + $i + '.out.txt')
  $e = Join-Path $env:TEMP ('jitter-' + $Tag + '-' + $i + '.err.txt')
  # --test-anim-fps：只跑"展开/收起各一次"的帧率段（探针内驱动，走产品同一路径）
  $p = Start-Process -FilePath $exe -ArgumentList @("--test-widget=$d") -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(600)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  Start-Sleep -Milliseconds 300
}

# 解析新增日志里的"动画结束"行
$text = ''
for ($k = 0; $k -lt 20; $k++) {
  try {
    $fs = [IO.File]::Open($today, 'Open', 'Read', 'ReadWrite')
    $fs.Seek($start, 'Begin') | Out-Null
    $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
    $text = $sr.ReadToEnd(); $sr.Close(); $fs.Close(); break
  } catch { Start-Sleep -Milliseconds 100 }
}
$rows = @()
foreach ($ln in ($text -split "`r?`n")) {
  if ($ln -match '动画结束 kind=(\d+).*frames=(\d+).*平均间隔=([\d.]+)ms 最大=([\d.]+)ms') {
    $rows += [pscustomobject]@{
      Kind = [int]$Matches[1]; Frames = [int]$Matches[2]
      Avg = [double]$Matches[3]; Max = [double]$Matches[4]
      Line = $ln.Trim()
    }
  }
}
if ($rows.Count -eq 0) { Emit '[采不到] 本次没有"动画结束"行 —— 先确认探针跑起来了'; exit 2 }
Emit ''
Emit ("采到 {0} 条动画记录" -f $rows.Count)
foreach ($r in $rows) { Emit ('  ' + $r.Line) }
Emit ''
$exp = @($rows | Where-Object { $_.Kind -eq 1 })
$col = @($rows | Where-Object { $_.Kind -eq 2 })
function Stat($set, $name) {
  if ($set.Count -eq 0) { Emit ("  {0}: 无样本" -f $name); return }
  $avg = ($set | Measure-Object -Property Avg -Average).Average
  $max = ($set | Measure-Object -Property Max -Maximum).Maximum
  $fr = ($set | Measure-Object -Property Frames -Average).Average
  $stall = @($set | Where-Object { $_.Max -gt 12.0 }).Count   # >12ms ≈ 漏 1 个以上刷新周期
  Emit ("  {0}: 轮数={1} 平均帧数={2:N1} 平均间隔={3:N2}ms 最大间隔={4:N2}ms 出现>12ms空档的轮数={5}" -f `
        $name, $set.Count, $fr, $avg, $max, $stall)
}
Stat $exp '展开'
Stat $col '收起'
$out = Join-Path $root ("docs\evidence\ANIM-jitter-{0}-{1}.log" -f $Tag, (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit 0
