#requires -Version 7.0
# 「面板外点击（捕获期内收到窗外一击）→ 收起」这条回归守卫的**双向证明**。
# 破坏点：把新分支的条件改成 `false && expanded_`（等价于"这条分支没写"）。
# 期望：--test-widget 报红于「捕获期内收到**窗外一击** → 收起（回归守卫）」。
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root   = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$target = Join-Path $root 'src\ui\FolderWindow.cpp'
$exe    = Join-Path $root 'build\bin\MacFolder.exe'
$build  = Join-Path $root 'tools\build-b1.cmd'

function Build {
  $o = Join-Path $env:TEMP 'oc-build.out'; $e = Join-Path $env:TEMP 'oc-build.err'
  $p = Start-Process cmd.exe -ArgumentList @('/c', ('"' + $build + '" Release')) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  while (-not $p.HasExited) { Start-Sleep -Milliseconds 400 }
  return $p.ExitCode
}
function Gate {
  $d = Join-Path $env:TEMP 'mf-oc-gate'
  if (Test-Path $d) { Remove-Item $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $o = Join-Path $env:TEMP 'oc.out'; $e = Join-Path $env:TEMP 'oc.err'
  $p = Start-Process $exe -ArgumentList @(('--test-widget=' + $d)) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  while (-not $p.HasExited) { Start-Sleep -Milliseconds 300 }
  $rep = Join-Path $d 'widget-report.txt'
  $txt = ''; for ($i = 0; $i -lt 20; $i++) { try { if (Test-Path $rep) { $txt = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8); break } } catch { Start-Sleep -Milliseconds 100 } }
  $fails = @($txt -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  return [pscustomobject]@{ Code = $p.ExitCode; Fails = $fails }
}

$orig = [IO.File]::ReadAllText($target)
$sha = (Get-FileHash $target -Algorithm SHA256).Hash

Write-Output '=== 控制组 ==='
if ((Build) -ne 0) { Write-Output 'build FAIL'; exit 2 }
$g0 = Gate
Write-Output ("  test-widget exit={0} fail={1}" -f $g0.Code, $g0.Fails.Count)
if ($g0.Code -ne 0) { Write-Output '控制组未全绿'; exit 2 }

Write-Output '=== 实验组（注入破坏：新分支条件改 false）==='
$anchor = 'if (expanded_) {'
$n = ([regex]::Matches($orig, [regex]::Escape($anchor))).Count
Write-Output ("  锚点出现次数 = {0}" -f $n)
if ($n -lt 1) { Write-Output 'ABORT 锚点未命中'; exit 2 }
# 只改**第一处**（即新增的 None 分支；它在 WM_LBUTTONDOWN 里，位于 handled 分支之后）
$idx = $orig.IndexOf('面板外点击（捕获期内收到窗外一击）')
if ($idx -lt 0) { Write-Output 'ABORT 未找到新分支'; exit 2 }
$condIdx = $orig.LastIndexOf($anchor, $idx)
if ($condIdx -lt 0) { Write-Output 'ABORT 未找到条件'; exit 2 }
$bad = $orig.Substring(0, $condIdx) + 'if (false && expanded_) {' + $orig.Substring($condIdx + $anchor.Length)
[IO.File]::WriteAllText($target, $bad, [Text.UTF8Encoding]::new($false))
if ((Build) -ne 0) { Write-Output 'build FAIL（破坏后）'; [IO.File]::WriteAllText($target, $orig, [Text.UTF8Encoding]::new($false)); exit 2 }
$g1 = Gate
Write-Output ("  test-widget exit={0} fail={1}" -f $g1.Code, $g1.Fails.Count)
foreach ($f in $g1.Fails) { Write-Output ('    ' + $f) }
$caught = ($g1.Code -ne 0) -and (@($g1.Fails | Where-Object { $_ -match '窗外一击' }).Count -ge 1)
Write-Output $(if ($caught) { '  [OK] 破坏被该断言抓到' } else { '  [FAIL] 未被抓到 —— 弱断言' })

Write-Output '=== 还原 ==='
[IO.File]::WriteAllText($target, $orig, [Text.UTF8Encoding]::new($false))
$ok = ((Get-FileHash $target -Algorithm SHA256).Hash -eq $sha)
Write-Output ("  sha256 一致: {0}" -f $ok)
$null = Build
$g2 = Gate
Write-Output ("  test-widget exit={0} fail={1}" -f $g2.Code, $g2.Fails.Count)
$verdict = $caught -and $ok -and ($g2.Code -eq 0)
Write-Output ("=== PROOF: {0} ===" -f $(if ($verdict) { 'PASS' } else { 'FAIL' }))
exit $(if ($verdict) { 0 } else { 2 })
