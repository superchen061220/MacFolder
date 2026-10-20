# B7d 反证实验：人为增加每帧工作量，看帧耗时/帧间隔如何响应。
#
# 判读模型：
#   模型①「行加」  帧耗时 = 工作 + 等待            => 注入 4ms 后帧耗时 ≈ 12.4ms
#   模型②「吸收」  帧耗时 ≈ max(工作, 刷新周期)     => 注入 4ms 后帧耗时仍 ≈ 8.4ms（直到工作 > 8.33）
# 结论用于决定：架构级"提交-等待解耦"到底有没有收益。
#
# 用法：pwsh -NoProfile -File tools/recheck/b7d-spin-probe.ps1
param()
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\B7d-spin-probe-{0}.log" -f $stamp)
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Host $s }

$prodLog = Join-Path $env:APPDATA ("MacFolder\MacFolder-{0}.log" -f (Get-Date -Format 'yyyyMMdd'))

function Run-One([double]$spin, [int]$rounds) {
  # 记录运行前日志长度，只解析本次新增的行（避免混入历史）
  $before = 0
  if (Test-Path $prodLog) { $before = (Get-Content $prodLog -Encoding UTF8 | Measure-Object).Count }

  $env:MF_B7D_SPIN_MS = if ($spin -gt 0) { "$spin" } else { $null }
  for ($i = 1; $i -le $rounds; $i++) {
    Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
    $out = Join-Path $env:TEMP ("b7d-spin-{0}-{1}-{2}.txt" -f $spin, $i, $stamp)
    # ⚠ 用 --trial（真实产品路径：默认展开 + 走 RunAnimationFrameLoop）。
    #   它**常驻不退出**（GUI 模式），所以要定时杀掉；与 measure-fps.ps1 同法。
    #   不用 --probe-* / --test-*：那些是手动驱动帧，帧间隔口径不同（实测 16.8ms vs 产品 9.7ms）。
    $p = Start-Process -FilePath $exe -ArgumentList '--trial' -WorkingDirectory $root `
          -PassThru -RedirectStandardOutput $out -RedirectStandardError ($out + '.err') -NoNewWindow
    Start-Sleep -Milliseconds 3500   # 足够跑完首轮展开（500ms）+ 收起
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 400
  }
  $env:MF_B7D_SPIN_MS = $null

  Start-Sleep -Milliseconds 300
  if (-not (Test-Path $prodLog)) { return @() }
  $all = Get-Content $prodLog -Encoding UTF8
  $new = if ($all.Count -gt $before) { $all[$before..($all.Count - 1)] } else { @() }
  $rows = @()
  foreach ($ln in $new) {
    if ($ln -match '动画结束 kind=(\d) .*frames=(\d+) 平均帧耗时=([\d.]+)ms 最大=([\d.]+)ms 平均间隔=([\d.]+)ms 最大=([\d.]+)ms 其中工作=([\d.]+)ms 等vsync=([\d.]+)ms.*渲染=([\d.]+)ms 提交=([\d.]+)ms') {
      $rows += [pscustomobject]@{
        Kind = [int]$Matches[1]; Frames = [int]$Matches[2]
        FrameMs = [double]$Matches[3]; MaxFrame = [double]$Matches[4]
        Interval = [double]$Matches[5]; MaxIv = [double]$Matches[6]
        Work = [double]$Matches[7]; Flush = [double]$Matches[8]
        Render = [double]$Matches[9]; Submit = [double]$Matches[10]
      }
    }
  }
  return $rows
}

Emit ("=== B7d 反证实验（人为增加每帧工作量）: {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe = {0}" -f $exe)
Emit ("exe sha256 = {0}" -f (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash)
Emit ''
Emit '注入方式：环境变量 MF_B7D_SPIN_MS（忙等，非 Sleep），在 UpdateLayeredContent 之后、DwmFlush 之前'
Emit ''

$cases = @(0.0, 4.0, 8.0, 14.0)
$summary = @()
foreach ($c in $cases) {
  $rows = Run-One $c 3
  $exp = $rows | Where-Object { $_.Kind -eq 1 }   # kind=1 展开
  if ($exp.Count -eq 0) {
    Emit ("注入 {0,5} ms : 未取到展开记录（跳过）" -f $c)
    continue
  }
  $avgFrame = ($exp | Measure-Object FrameMs -Average).Average
  $avgIv = ($exp | Measure-Object Interval -Average).Average
  $avgFrames = ($exp | Measure-Object Frames -Average).Average
  $avgWork = ($exp | Measure-Object Work -Average).Average
  $avgFlush = ($exp | Measure-Object Flush -Average).Average
  Emit ("注入 {0,5} ms : 帧耗时={1,6:F2}ms 间隔={2,6:F2}ms 工作={3,5:F2}ms flush={4,5:F2}ms 帧数={5,5:F1}  (n={6})" -f `
        $c, $avgFrame, $avgIv, $avgWork, $avgFlush, $avgFrames, $exp.Count)
  $summary += [pscustomobject]@{ Spin = $c; Frame = $avgFrame; Iv = $avgIv; Work = $avgWork; Flush = $avgFlush; Frames = $avgFrames }
}

Emit ''
Emit '=== 判读 ==='
if ($summary.Count -ge 2) {
  $base = $summary | Where-Object { $_.Spin -eq 0 } | Select-Object -First 1
  foreach ($s in ($summary | Where-Object { $_.Spin -gt 0 })) {
    if ($null -eq $base) { continue }
    $dFrame = $s.Frame - $base.Frame
    $verdict = if ($dFrame -ge ($s.Spin * 0.7)) { '行加（工作被叠加到周期上）' }
               elseif ($dFrame -le ($s.Spin * 0.35)) { '吸收（工作被刷新周期吃掉）' }
               else { '部分吸收' }
    Emit ("注入 {0,4:F0}ms -> 帧耗时变化 {1}ms  => {2}" -f $s.Spin, $dFrame.ToString('+0.00;-0.00'), $verdict)
  }
}

[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Host ("log: {0}" -f $logPath)
