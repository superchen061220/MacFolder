# ζ A/B：同一 exe、不同 MF_SPRING_ZETA，测抖动率与过冲幅度。
# 用途：回答"弹簧尾部是不是抖动主因"，并给用户目视选择的一手数据。
param([double[]]$Zetas = @(0.80, 0.88, 0.92, 0.95, 1.00), [int]$Runs = 3)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$vsync = 8.33

Write-Host ("=== Zeta A/B  (exe sha256={0}) ===" -f (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash)
Write-Host ("刷新周期基准: {0}ms  抖动阈值: {1:F2}ms" -f $vsync, (1.5 * $vsync))
Write-Host ''

$results = @()
foreach ($z in $Zetas) {
  $env:MF_SPRING_ZETA = "$z"
  $expRates = @(); $colRates = @(); $overshoots = @(); $tailFrames = @(); $framesN = @()
  for ($i = 1; $i -le $Runs; $i++) {
    $d = Join-Path $env:TEMP ("mf-z-{0}-{1}" -f $z, $i)
    if (Test-Path $d) { Remove-Item -LiteralPath $d -Recurse -Force }
    New-Item -ItemType Directory -Path $d -Force | Out-Null
    Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 400
    $p = Start-Process -FilePath $exe -ArgumentList ("--test-widget=" + $d) -WorkingDirectory $root `
          -PassThru -RedirectStandardOutput (Join-Path $d 'o.txt') -RedirectStandardError (Join-Path $d 'e.txt')
    $p.WaitForExit()

    # 抖动率与帧数：从报告取
    $rep = Join-Path $d 'widget-report.txt'
    if (Test-Path $rep) {
      $txt = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8)
      $m1 = [regex]::Match($txt, '展开实测=([\d.]+)%'); if ($m1.Success) { $expRates += [double]$m1.Groups[1].Value }
      $m2 = [regex]::Match($txt, '收起实测=([\d.]+)%'); if ($m2.Success) { $colRates += [double]$m2.Groups[1].Value }
      foreach ($mm in [regex]::Matches($txt, '展开第 \d 轮：frames=(\d+)')) { $framesN += [int]$mm.Groups[1].Value }
    }
    # 过冲幅度与"尾段帧数"：直接从逐帧 trace 算（不依赖产品的聚合）
    $tf = Join-Path $d 'd54-trace-expand-1.txt'
    if (Test-Path $tf) {
      $maxProg = 0.0; $tail = 0
      foreach ($ln in (Get-Content $tf -Encoding UTF8)) {
        if ($ln -match '^\s+\d+\s+[\d.]+\s+([\d.]+)') {
          $pg = [double]$Matches[1]
          if ($pg -gt $maxProg) { $maxProg = $pg }
          if ($pg -ge 0.99) { $tail++ }
        }
      }
      if ($maxProg -gt 0) { $overshoots += (($maxProg - 1.0) * 100.0) }
      $tailFrames += $tail
    }
    Start-Sleep -Milliseconds 300
  }
  $env:MF_SPRING_ZETA = $null

  $avgExp = if ($expRates.Count) { ($expRates | Measure-Object -Average).Average } else { -1 }
  $avgCol = if ($colRates.Count) { ($colRates | Measure-Object -Average).Average } else { -1 }
  $avgOs  = if ($overshoots.Count) { ($overshoots | Measure-Object -Average).Average } else { -1 }
  $avgTail = if ($tailFrames.Count) { ($tailFrames | Measure-Object -Average).Average } else { -1 }
  $greenRuns = 0
  for ($k = 0; $k -lt [Math]::Min($expRates.Count, $colRates.Count); $k++) {
    if ($expRates[$k] -le 3 -and $colRates[$k] -le 3) { $greenRuns++ }
  }

  Write-Host ("zeta={0:F2}  展开抖动={1,6:F1}%  收起抖动={2,6:F1}%  过冲={3,5:F2}%  尾段帧(p>=0.99)={4,4:F1}  全绿={5}/{6}" -f `
    $z, $avgExp, $avgCol, $avgOs, $avgTail, $greenRuns, $Runs)
  $results += [pscustomobject]@{ Zeta = $z; Exp = $avgExp; Col = $avgCol; Overshoot = $avgOs; Tail = $avgTail; Green = $greenRuns }
}

Write-Host ''
Write-Host '=== 汇总表 ==='
$results | Format-Table -AutoSize | Out-String -Width 100 | Write-Host
