#requires -Version 7.0
# 帧率采样：跑 N 轮真实启动，从产品日志里取「动画结束 kind=1 frames=N」**及其帧诊断字段**，
# 用于**优化前后对比**，不注入任何输入。
#
# 为什么要把诊断字段一起采（2026-10-15 B7c）：
#   只采"帧数"无法判"帧数被什么限制"。产品日志现在同时给出
#   `平均帧耗时 / 最大帧耗时 / 平均间隔 / 最大间隔` ——
#   **帧耗时小、间隔大 ⇒ 瓶颈是唤醒节拍**（定时器粒度 / vsync 对齐）；
#   **帧耗时接近间隔 ⇒ 瓶颈才是计算量**。B7c 的根因就是靠这组数定下来的（见 known-issues KI-125）。
#
# 用法：pwsh -NoProfile -File tools/recheck/measure-fps.ps1 [-Runs 3] [-Tag b7c]
# 退出码：0 = 采到数据；2 = 一轮都没采到
param([int]$Runs = 3, [string]$Tag = 'anim')
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$logDir = Join-Path $env:APPDATA 'MacFolder'
$today = Join-Path $logDir ('MacFolder-{0}.log' -f (Get-Date -Format 'yyyyMMdd'))
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$evPath = Join-Path $root ("docs\evidence\{0}-fps-{1}.log" -f $Tag, $stamp)

# ⚠ 上限必须**实测**，不能假设 60Hz（2026-10-15 实测教训）：本机是 **120Hz** 面板，
#   300ms 动画的物理上限是 36 帧而不是 18 —— 早先"达成率 61%"是按 60Hz 算的，量纲就错了。
$vc = Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue |
      Sort-Object CurrentHorizontalResolution -Descending | Select-Object -First 1
$hz = if ($vc -and $vc.CurrentRefreshRate) { [double]$vc.CurrentRefreshRate } else { 60.0 }
$idealFrames = [math]::Round(300.0 / (1000.0 / $hz), 1)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

function Read-New([int]$start) {
  for ($k = 0; $k -lt 20; $k++) {
    try {
      $fs = [IO.File]::Open($today, 'Open', 'Read', 'ReadWrite')
      $fs.Seek($start, 'Begin') | Out-Null
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close(); return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}

Emit ("# 证据: {0}-fps" -f $Tag)
Emit ("命令: pwsh -NoProfile -File tools/recheck/measure-fps.ps1 -Runs {0} -Tag {1}" -f $Runs, $Tag)
Emit ("环境: PowerShell {0} / exe sha256={1}" -f $PSVersionTable.PSVersion, (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash)
Emit ("显示: {0} @ {1}Hz（**实测**；300ms 动画的物理上限 = {2} 帧）" -f $vc.Name, $hz, $idealFrames)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

$frames = @()
$rows = @()
for ($i = 1; $i -le $Runs; $i++) {
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 500
  $start = 0
  if (Test-Path $today) { $start = (Get-Item $today).Length }
  $p = Start-Process $exe -ArgumentList '--trial' -WorkingDirectory $root -PassThru
  Start-Sleep -Seconds 3
  if (-not $p.HasExited) { try { $p.Kill($true) } catch {} }
  Start-Sleep -Milliseconds 400
  $txt = Read-New $start
  # 展开动画：kind=1（含**时长**与帧诊断字段；旧版日志没有那几项，故用可选组匹配）
  $m = [regex]::Matches($txt, 'FolderWindow: 动画结束 kind=1 时长=(\d+)ms frames=(\d+)(?: 平均帧耗时=([\d.]+)ms 最大=([\d.]+)ms 平均间隔=([\d.]+)ms 最大=([\d.]+)ms)?')
  if ($m.Count -gt 0) {
    $g = $m[$m.Count - 1]
    $dur = [int]$g.Groups[1].Value
    $n = [int]$g.Groups[2].Value
    $frames += $n
    $rows += [pscustomobject]@{
      Run = $i; Frames = $n; Dur = $dur
      AvgWork = $g.Groups[3].Value; MaxWork = $g.Groups[4].Value
      AvgIv = $g.Groups[5].Value; MaxIv = $g.Groups[6].Value
    }
    Emit ("  轮 {0}: 时长={1}ms frames={2} 平均帧耗时={3}ms 最大={4}ms 平均间隔={5}ms 最大={6}ms" -f `
          $i, $dur, $n, $g.Groups[3].Value, $g.Groups[4].Value, $g.Groups[5].Value, $g.Groups[6].Value)
  } else {
    Emit ("  轮 {0}: 未采到展开动画（跳过）" -f $i)
  }
}
if ($frames.Count -gt 0) {
  $avg = ($frames | Measure-Object -Average).Average
  # 上限必须按**该段动画的实际时长**算（时长随契约变：D30 后展开 = 500ms）
  $dur = if ($rows.Count -gt 0) { $rows[-1].Dur } else { 500 }
  $idealFrames = [math]::Round($dur / (1000.0 / $hz), 1)
  Emit ("展开动画帧数: {0} 轮 = [{1}]  平均={2:N1}（动画时长 {3}ms）" -f $frames.Count, ($frames -join ','), $avg, $dur)
  Emit ("  实测显示 {0}Hz ⇒ {1}ms 的物理上限 ≈ {2} 帧；达成率={3:P0}（换算帧率 ≈ {4:N0} fps）" -f `
        $hz, $dur, $idealFrames, ($avg / $idealFrames), ($avg / ($dur / 1000.0)))
  Emit ''
  Emit '判据说明（B7c）：**平均帧耗时 vs 平均间隔** 的差额就是"在等下一次唤醒"的时间。'
  Emit '  差额大 ⇒ 瓶颈在唤醒节拍（定时器粒度/vsync 对齐），不在计算量。'
} else {
  Emit '未采到任何展开动画帧数'
}
Emit '--- 原始输出结束 ---'
Emit '允许差异区域: 帧数随开发机负载波动（±1–2 帧）；结论看**多轮一致性与量级**，不逐轮相等'

$dir = Split-Path -Parent $evPath
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($evPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $evPath)
if ($frames.Count -gt 0) { exit 0 }
exit 2
