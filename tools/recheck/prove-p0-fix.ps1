#requires -Version 7.0
# P0 修复的双向证明：把修复**故意改回旧行为**，门禁必须报红；还原后必须回绿。
#
# 为什么必须做（项目纪律，KI-074/080/082/088/092/102 同族已 11 次）：
#   "一个永远失败的夹具与一个永远不会失败的夹具同样危险"。
#   只报绿不足以证明新断言真的能抓到 P0 的回归。
#
# 破坏点：把 WM_ACTIVATE(WA_INACTIVE) 分支改回"收起"。
# 期望：test-widget 报红 1 条（"WA_INACTIVE **不**收起"），且退出码非 0。
#
# 用法：pwsh -NoProfile -File tools/recheck/prove-p0-fix.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$target = Join-Path $root 'src\ui\FolderWindow.cpp'
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$buildCmd = Join-Path $root 'tools\build-b1.cmd'

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

function Sha256([string]$p) { return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
function Run-Capture([string]$exe, [string[]]$argv, [string]$tag, [string]$wd) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt')
  $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $out = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Code = $p.ExitCode; Out = $out }
}
function Build {
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', ('"' + $buildCmd + '" Release')) `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput (Join-Path $env:TEMP 'p0-build.out') `
        -RedirectStandardError (Join-Path $env:TEMP 'p0-build.err')
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
  return $p.ExitCode
}
function Gate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-p0-' + $tag)
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $r = Run-Capture $exe @(('--test-widget=' + $d)) $tag $root
  $rep = Join-Path $d 'widget-report.txt'
  $text = if (Test-Path -LiteralPath $rep) { [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8) } else { '' }
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  return [pscustomobject]@{ Code = $r.Code; Fails = $fails }
}

Emit "=== P0 修复双向证明 ==="
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))

# ---------- 控制组：现状（已修）必须全绿 ----------
Emit ''
Emit '[控制组] 现状（已修）—— 期望：门禁全绿'
$rc0 = Build
Emit ("  build rc={0}" -f $rc0)
if ($rc0 -ne 0) { Emit '  [ABORT] 控制组构建失败，证明无法进行'; exit 2 }
$g0 = Gate 'control'
Emit ("  --test-widget exit={0} 非自证FAIL={1}" -f $g0.Code, $g0.Fails.Count)
if ($g0.Code -ne 0 -or $g0.Fails.Count -ne 0) {
  Emit '  [FAIL] 控制组未全绿 —— 修复本身有问题，先修它再做证明'
  [IO.File]::WriteAllText((Join-Path $root 'docs\evidence\P0-fix-proof.log'), ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
  exit 2
}
Emit '  [OK] 控制组全绿'

# ---------- 实验组：注入破坏（改回旧行为）必须报红 ----------
$orig = [IO.File]::ReadAllText($target)
$origSha = Sha256 $target
Emit ''
Emit '[实验组] 注入破坏：WA_INACTIVE 改回"收起"（旧行为）'
Emit ("  破坏前 sha256 = {0}" -f $origSha)

# 破坏：把 WA_INACTIVE 的分析分支从"仅记录"改回"收起"（即 P0 的旧行为）。
#   ⚠ 锚点必须**唯一**。首版用 "仅记录）" —— 它同时出现在 WM_ACTIVATE 与 WM_KILLFOCUS
#     两处（锚点计数=2，脚本按设计中止，没有破坏到别处）。
#     这里改用只属于 WA_INACTIVE 分支的 "新前台 cls="，并校验唯一性。
$anchor = '新前台 cls='
$n = ([regex]::Matches($orig, [regex]::Escape($anchor))).Count
Emit ("  锚点出现次数 = {0}" -f $n)
if ($n -ne 1) {
  Emit '  [ABORT] 锚点不唯一 —— 会破坏到别的地方，证明无法进行'
  exit 2
}
$broken = $orig.Replace(
  '        HWND fg = GetForegroundWindow();' + "`n" + '        wchar_t cls[128]{};',
  '        SetExpanded(false);  // SABOTAGE: restore old WA_INACTIVE-collapses behaviour' + "`n" +
  '        HWND fg = GetForegroundWindow();' + "`n" + '        wchar_t cls[128]{};')

if ($broken -eq $orig) {
  Emit '  [ABORT] 破坏点未命中（源码与预期不符）—— 不做无根据的证明'
  exit 2
}
[IO.File]::WriteAllText($target, $broken, [Text.UTF8Encoding]::new($false))
Emit '  已注入破坏'

$rc1 = Build
Emit ("  build rc={0}（破坏后仍须能构建）" -f $rc1)
$g1 = Gate 'sabotage'
Emit ("  --test-widget exit={0} 非自证FAIL={1}" -f $g1.Code, $g1.Fails.Count)
foreach ($f in $g1.Fails) { Emit ('    ' + $f) }

$caught = ($g1.Code -ne 0) -and ($g1.Fails.Count -ge 1)
if ($caught) { Emit '  [OK] 破坏被断言抓到（门禁报红）' }
else { Emit '  [FAIL] 破坏**未被**抓到 —— 新断言是弱断言，证明不成立' }

# ---------- 还原 ----------
Emit ''
Emit '[还原] 按 sha256 逐字节还原'
[IO.File]::WriteAllText($target, $orig, [Text.UTF8Encoding]::new($false))
$backSha = Sha256 $target
Emit ("  还原后 sha256 = {0}" -f $backSha)
$restored = ($backSha -eq $origSha)
Emit ("  与破坏前一致: {0}" -f $(if ($restored) { '是' } else { '否 !!' }))

$rc2 = Build
$g2 = Gate 'restored'
Emit ("  build rc={0}" -f $rc2)
Emit ("  --test-widget exit={0} 非自证FAIL={1}" -f $g2.Code, $g2.Fails.Count)
$greenAgain = ($g2.Code -eq 0) -and ($g2.Fails.Count -eq 0)
Emit ("  [ {0} ] 还原后回绿" -f $(if ($greenAgain) { 'OK' } else { 'FAIL' }))

Emit ''
$verdict = ($caught -and $restored -and $greenAgain)
Emit ("=== PROOF: {0} ===" -f $(if ($verdict) { 'PASS（破坏能红、还原能绿）' } else { 'FAIL' }))
$out = Join-Path $root ("docs\evidence\P0-fix-proof-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit $(if ($verdict) { 0 } else { 2 })
