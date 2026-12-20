#requires -Version 7.0
# MacFolder 一键检查：增量构建 + 快速冒烟门禁（给 Agent 用，失败只回显尾部）
# 用法:
#   pwsh -NoProfile -File tools\agent\check.ps1                 # 构建 Release + 跑 --test-config / --test-layout
#   pwsh -NoProfile -File tools\agent\check.ps1 -SkipBuild      # 只跑门禁
#   pwsh -NoProfile -File tools\agent\check.ps1 -Tests '--test-settings','--test-undo'
param(
  [switch]$SkipBuild,
  [string[]]$Tests = @('--test-config', '--test-layout'),
  [int]$TimeoutSec = 180
)
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'

if (-not $SkipBuild) {
  $blog = Join-Path $env:TEMP 'mf-agent-build.log'
  $sw = [Diagnostics.Stopwatch]::StartNew()
  & (Join-Path $root 'tools\build-b1.cmd') Release *> $blog
  $bc = $LASTEXITCODE
  $sw.Stop()
  if ($bc -ne 0) {
    Write-Output ("BUILD FAIL exit={0} ({1:n1}s)" -f $bc, $sw.Elapsed.TotalSeconds)
    Get-Content -LiteralPath $blog -Tail 25 -Encoding utf8
    exit $bc
  }
  Write-Output ("BUILD OK Release ({0:n1}s)" -f $sw.Elapsed.TotalSeconds)
}

if (-not (Test-Path -LiteralPath $exe)) { Write-Output "FAIL missing exe: $exe"; exit 3 }

$bad = 0
foreach ($t in $Tests) {
  $name = $t.TrimStart('-')
  $o = Join-Path $env:TEMP ("mf-agent-{0}.out.txt" -f $name)
  $e = Join-Path $env:TEMP ("mf-agent-{0}.err.txt" -f $name)
  $sw = [Diagnostics.Stopwatch]::StartNew()
  $p = Start-Process -FilePath $exe -ArgumentList $t -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $done = $p.WaitForExit($TimeoutSec * 1000)
  $sw.Stop()
  if (-not $done) {
    try { $p.Kill($true) } catch {}
    Write-Output ("FAIL {0} timeout>{1}s" -f $t, $TimeoutSec)
    $bad++
    continue
  }
  $code = $p.ExitCode
  if ($code -eq 0) {
    Write-Output ("PASS {0} ({1:n1}s)" -f $t, $sw.Elapsed.TotalSeconds)
  } else {
    Write-Output ("FAIL {0} exit={1} ({2:n1}s)" -f $t, $code, $sw.Elapsed.TotalSeconds)
    if (Test-Path -LiteralPath $o) { Get-Content -LiteralPath $o -Tail 8 -Encoding utf8 }
    if (Test-Path -LiteralPath $e) { Get-Content -LiteralPath $e -Tail 4 -Encoding utf8 }
    $bad++
  }
}
if ($bad -gt 0) { exit 2 }
exit 0
