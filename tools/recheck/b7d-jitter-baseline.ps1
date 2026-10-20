# 宁静环境对照：连跑 N 次 test-widget，统计展开/收起抖动率。
# 目的：确认"抖动率门禁报红"是环境漂移还是代码问题。
param([int]$Runs = 4)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'

Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 2

$rows = @()
for ($i = 1; $i -le $Runs; $i++) {
  $d = Join-Path $env:TEMP ("mf-quiet-{0}" -f $i)
  if (Test-Path $d) { Remove-Item -LiteralPath $d -Recurse -Force }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  $o = Join-Path $d 'stdout.txt'
  $e = Join-Path $d 'stderr.txt'
  $p = Start-Process -FilePath $exe -ArgumentList ("--test-widget=" + $d) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $p.WaitForExit()
  $rep = Join-Path $d 'widget-report.txt'
  $exp = -1; $col = -1
  if (Test-Path $rep) {
    $txt = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8)
    $m1 = [regex]::Match($txt, '展开实测=([\d.]+)%')
    $m2 = [regex]::Match($txt, '收起实测=([\d.]+)%')
    if ($m1.Success) { $exp = [double]$m1.Groups[1].Value }
    if ($m2.Success) { $col = [double]$m2.Groups[1].Value }
  }
  $rows += [pscustomobject]@{ Run = $i; Exit = $p.ExitCode; Expand = $exp; Collapse = $col }
  Write-Host ("run{0}: exit={1}  展开抖动={2}%  收起抖动={3}%" -f $i, $p.ExitCode, $exp, $col)
  Start-Sleep -Milliseconds 800
}

Write-Host ''
$e2 = ($rows | Where-Object { $_.Expand -ge 0 } | Measure-Object Expand -Average)
$c2 = ($rows | Where-Object { $_.Collapse -ge 0 } | Measure-Object Collapse -Average)
Write-Host ("展开抖动率 均值={0:F2}%  （上界 3%）" -f $e2.Average)
Write-Host ("收起抖动率 均值={0:F2}%  （上界 3%）" -f $c2.Average)
$redExp = ($rows | Where-Object { $_.Expand -gt 3 }).Count
$redCol = ($rows | Where-Object { $_.Collapse -gt 3 }).Count
Write-Host ("报红次数: 展开 {0}/{1} · 收起 {2}/{3}" -f $redExp, $Runs, $redCol, $Runs)
