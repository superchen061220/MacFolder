# 精确量化：长间隔的分布（多少个、多长、落在哪一帧）
# 直接读 D54 逐帧 trace，不依赖门禁的聚合结论。
param([int]$Runs = 3)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$vsync = 8.33

Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 2

for ($i = 1; $i -le $Runs; $i++) {
  $d = Join-Path $env:TEMP ("mf-detail-{0}" -f $i)
  if (Test-Path $d) { Remove-Item -LiteralPath $d -Recurse -Force }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  $p = Start-Process -FilePath $exe -ArgumentList ("--test-widget=" + $d) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput (Join-Path $d 'o.txt') -RedirectStandardError (Join-Path $d 'e.txt')
  $p.WaitForExit()

  foreach ($kind in @('expand', 'collapse')) {
    $f = Join-Path $d ("d54-trace-{0}-1.txt" -f $kind)
    if (-not (Test-Path $f)) { continue }
    $lines = Get-Content $f -Encoding UTF8 | Where-Object { $_ -match '^\s+\d+' }
    $ivs = @()
    $prevProg = $null
    $moving = 0; $long = 0; $longList = @()
    foreach ($ln in $lines) {
      if ($ln -match '^\s+(\d+)\s+([\d.]+)\s+([\d.]+)') {
        $iv = [double]$Matches[2]
        $prog = [double]$Matches[3]
        if ($iv -gt 0) {
          $d2 = if ($null -ne $prevProg) { [math]::Abs($prog - $prevProg) } else { 1.0 }
          if ($d2 -ge 0.0015) {
            $moving++
            if ($iv -gt 1.5 * $vsync) { $long++; $longList += ("p={0:F3}:{1:F1}ms" -f $prog, $iv) }
          }
        }
        $prevProg = $prog
      }
    }
    Write-Host ("run{0} {1,8}: 可见运动帧={2,3}  超 12.5ms 的间隔={3,2}  抖动率={4,5:F1}%" -f `
      $i, $kind, $moving, $long, $(if ($moving -gt 0) { 100.0 * $long / $moving } else { 0 }))
    if ($longList.Count -gt 0) {
      Write-Host ("          长间隔位置: " + ($longList -join ' '))
    }
  }
  Write-Host ''
}
