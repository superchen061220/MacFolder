#requires -Version 7.0
# 「动画默认自己播、与系统设置解耦」的**双向证明**。
#
# 为什么必须做（项目纪律；同族已 13 次）：只报绿不足以证明新断言能抓到"重新耦合回系统设置"。
#
# 破坏点：让 Animator::animationsEnabled() 的默认分支**退回**读系统值
#         （即旧实现 `return SystemAnimationsEnabled();`）。
# 本机 SPI_GETCLIENTAREAANIMATION = 0 ⇒ 破坏后默认变"关"。
# 期望：--test-widget 报红于「默认口径：动画为开（不跟随系统「动画效果」）」等断言。
#
# 用法：pwsh -NoProfile -File tools/recheck/prove-anim-default.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root     = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$target   = Join-Path $root 'src\ui\Animator.cpp'
$exe      = Join-Path $root 'build\bin\MacFolder.exe'
$buildCmd = Join-Path $root 'tools\build-b1.cmd'

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Sha256([string]$p) { return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }

function Build {
  $o = Join-Path $env:TEMP 'animdef-build.out'; $e = Join-Path $env:TEMP 'animdef-build.err'
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', ('"' + $buildCmd + '" Release')) `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
  return $p.ExitCode
}

function Gate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-animdef-' + $tag)
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $o = Join-Path $env:TEMP ($tag + '.out.txt'); $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList @(('--test-widget=' + $d)) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $rep = Join-Path $d 'widget-report.txt'
  $text = ''
  for ($i = 0; $i -lt 20; $i++) {
    try { if (Test-Path -LiteralPath $rep) { $text = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8); break } }
    catch { Start-Sleep -Milliseconds 100 }
  }
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  return [pscustomobject]@{ Code = $p.ExitCode; Fails = $fails }
}

Emit "=== 动画默认口径 双向证明（与系统设置解耦） ==="
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))

Emit ''
Emit '[控制组] 现状 —— 期望：门禁全绿'
$rc0 = Build
Emit ("  build rc={0}" -f $rc0)
if ($rc0 -ne 0) { Emit '  [ABORT] 控制组构建失败'; exit 2 }
$g0 = Gate 'control'
Emit ("  --test-widget exit={0} 非自证FAIL={1}" -f $g0.Code, $g0.Fails.Count)
if ($g0.Code -ne 0 -or $g0.Fails.Count -ne 0) { Emit '  [FAIL] 控制组未全绿'; exit 2 }
Emit '  [OK] 控制组全绿'

$orig = [IO.File]::ReadAllText($target)
$origSha = Sha256 $target
Emit ''
Emit '[实验组] 注入破坏：默认分支退回读系统设置（旧实现的耦合）'
Emit ("  破坏前 sha256 = {0}" -f $origSha)

$anchor = '  if (animEnabledOverride_ >= 0) return animEnabledOverride_ != 0;' + "`n" + '  return true;'
$n = ([regex]::Matches($orig, [regex]::Escape($anchor))).Count
Emit ("  锚点出现次数 = {0}" -f $n)
if ($n -ne 1) { Emit '  [ABORT] 锚点不唯一'; exit 2 }

$broken = $orig.Replace($anchor,
  '  if (animEnabledOverride_ >= 0) return animEnabledOverride_ != 0;' + "`n" +
  '  return SystemAnimationsEnabled();  // SABOTAGE: 退回"跟随系统"')
[IO.File]::WriteAllText($target, $broken, [Text.UTF8Encoding]::new($false))
Emit '  已注入破坏'

$rc1 = Build
Emit ("  build rc={0}" -f $rc1)
$g1 = Gate 'sabotage'
Emit ("  --test-widget exit={0} 非自证FAIL={1}" -f $g1.Code, $g1.Fails.Count)
foreach ($f in $g1.Fails) { Emit ('    ' + $f) }
$caught = ($g1.Code -ne 0) -and ($g1.Fails.Count -ge 1)
if ($caught) { Emit '  [OK] 破坏被断言抓到（门禁报红）' }
else { Emit '  [FAIL] 破坏**未被**抓到 —— 新断言是弱断言，证明不成立' }

Emit ''
Emit '[还原] 按 sha256 逐字节还原'
[IO.File]::WriteAllText($target, $orig, [Text.UTF8Encoding]::new($false))
$backSha = Sha256 $target
$restored = ($backSha -eq $origSha)
Emit ("  还原后与破坏前一致: {0}" -f $(if ($restored) { '是' } else { '否 !!' }))
$rc2 = Build
$g2 = Gate 'restored'
Emit ("  build rc={0}" -f $rc2)
Emit ("  --test-widget exit={0} 非自证FAIL={1}" -f $g2.Code, $g2.Fails.Count)
$greenAgain = ($g2.Code -eq 0) -and ($g2.Fails.Count -eq 0)
Emit ("  [ {0} ] 还原后回绿" -f $(if ($greenAgain) { 'OK' } else { 'FAIL' }))

Emit ''
$verdict = ($caught -and $restored -and $greenAgain)
Emit ("=== PROOF: {0} ===" -f $(if ($verdict) { 'PASS（破坏能红、还原能绿）' } else { 'FAIL' }))
$out = Join-Path $root ("docs\evidence\ANIM-default-proof-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit $(if ($verdict) { 0 } else { 2 })
