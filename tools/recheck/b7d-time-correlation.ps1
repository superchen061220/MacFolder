# 时间相关性测试：同一二进制、间隔跑多轮，看抖动是否随"时刻"变化。
# 若抖动与时刻强相关（有的时刻全绿、有的时刻全红）=> 外部周期性干扰。
# 若抖动稳定偏高/偏低               => 代码/参数问题。
param([int]$Rounds = 8, [int]$GapSec = 10)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'

Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 2

$rows = @()
for ($i = 1; $i -le $Rounds; $i++) {
  $d = Join-Path $env:TEMP ("mf-time-{0}" -f $i)
  if (Test-Path $d) { Remove-Item -LiteralPath $d -Recurse -Force }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  $o = Join-Path $d 'stdout.txt'; $e = Join-Path $d 'stderr.txt'
  $p = Start-Process -FilePath $exe -ArgumentList ("--test-widget=" + $d) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $p.WaitForExit()

  $rep = Join-Path $d 'widget-report.txt'
  $exp = -1; $col = -1; $expMed = -1
  if (Test-Path $rep) {
    $txt = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8)
    $m1 = [regex]::Match($txt, '展开实测=([\d.]+)%')
    $m2 = [regex]::Match($txt, '收起实测=([\d.]+)%')
    if ($m1.Success) { $exp = [double]$m1.Groups[1].Value }
    if ($m2.Success) { $col = [double]$m2.Groups[1].Value }
    # 展开第 1 轮的"运动样本中位"是离散度最直接的量
    $m3 = [regex]::Match($txt, '展开第 1 轮：.*?运动样本中位=([\d.]+)')
    if ($m3.Success) { $expMed = [double]$m3.Groups[1].Value }
  }
  $rows += [pscustomobject]@{ Run = $i; Time = (Get-Date -Format 'HH:mm:ss'); Exit = $p.ExitCode
                              Exp = $exp; Col = $col; Med = $expMed }
  Write-Host ("run{0} @{1}: exit={2}  展开={3,6:F1}%  收起={4,6:F1}%  运动样本中位={5,6:F2}ms" -f `
    $i, $rows[-1].Time, $p.ExitCode, $exp, $col, $expMed)
  if ($i -lt $Rounds) { Start-Sleep -Seconds $GapSec }
}

Write-Host ''
Write-Host '=== 汇总 ==='
$green = ($rows | Where-Object { $_.Exp -le 3 -and $_.Col -le 3 }).Count
Write-Host ("全绿: {0}/{1}" -f $green, $Rounds)
$expVals = $rows | Where-Object { $_.Exp -ge 0 } | Select-Object -ExpandProperty Exp
if ($expVals.Count -gt 0) {
  Write-Host ("展开抖动率: 最小={0:F1}%  最大={1:F1}%  均值={2:F1}%" -f `
    ($expVals | Measure-Object -Minimum).Minimum, ($expVals | Measure-Object -Maximum).Maximum,
    ($expVals | Measure-Object -Average).Average)
}
$medVals = $rows | Where-Object { $_.Med -ge 0 } | Select-Object -ExpandProperty Med
if ($medVals.Count -gt 0) {
  Write-Host ("运动样本间隔中位: 最小={0:F2}ms  最大={1:F2}ms （理想 <= 8.33*1.15=9.58）" -f `
    ($medVals | Measure-Object -Minimum).Minimum, ($medVals | Measure-Object -Maximum).Maximum)
}
