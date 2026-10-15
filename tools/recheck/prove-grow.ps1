#requires -Version 7.0
# 窗口生长 + Launchpad 式交叉淡变的**双向证明**。
#
# 为什么必须做（项目纪律；KI-074/080/082/088/092/102/105 同族已 12 次）：
#   "一个永远失败的夹具与一个永远不会失败的夹具同样危险"。
#   只报绿不足以证明新断言真的能抓到"窗口不再生长"这类回归。
#
# 破坏点：让 AnimatedWidgetRect() **恒返回终态矩形**（即旧的"第一帧瞬跳终态"行为）。
# 期望：--test-widget 报红（画布面积不再递增；形变起点也不再等于收起态）。
#
# 用法：pwsh -NoProfile -File tools/recheck/prove-grow.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root     = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$target   = Join-Path $root 'src\ui\FolderWindow.cpp'
$exe      = Join-Path $root 'build\bin\MacFolder.exe'
$buildCmd = Join-Path $root 'tools\build-b1.cmd'

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Sha256([string]$p) { return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }

function Build {
  $o = Join-Path $env:TEMP 'grow-build.out'; $e = Join-Path $env:TEMP 'grow-build.err'
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', ('"' + $buildCmd + '" Release')) `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
  return $p.ExitCode
}

function Gate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-grow-' + $tag)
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

Emit "=== 窗口生长 + 交叉淡变 双向证明 ==="
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))

# ---------- 控制组 ----------
Emit ''
Emit '[控制组] 现状 —— 期望：门禁全绿'
$rc0 = Build
Emit ("  build rc={0}" -f $rc0)
if ($rc0 -ne 0) { Emit '  [ABORT] 控制组构建失败'; exit 2 }
$g0 = Gate 'control'
Emit ("  --test-widget exit={0} 非自证FAIL={1}" -f $g0.Code, $g0.Fails.Count)
if ($g0.Code -ne 0 -or $g0.Fails.Count -ne 0) {
  Emit '  [FAIL] 控制组未全绿 —— 先修它，再做证明'
  exit 2
}
Emit '  [OK] 控制组全绿'

# ---------- 实验组：注入破坏 ----------
$orig = [IO.File]::ReadAllText($target)
$origSha = Sha256 $target
Emit ''
Emit '[实验组] 注入破坏：AnimatedWidgetRect 恒返回终态矩形（旧的"瞬跳终态"行为）'
Emit ("  破坏前 sha256 = {0}" -f $origSha)

$anchor = 'RECT FolderWindow::AnimatedWidgetRect(double progress) const {'
$n = ([regex]::Matches($orig, [regex]::Escape($anchor))).Count
Emit ("  锚点出现次数 = {0}" -f $n)
if ($n -ne 1) { Emit '  [ABORT] 锚点不唯一'; exit 2 }

$broken = $orig.Replace($anchor,
  $anchor + "`n  return layout_.widget;  // SABOTAGE: 恒终态（不生长）")
if ($broken -eq $orig) { Emit '  [ABORT] 破坏点未命中'; exit 2 }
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
$out = Join-Path $root ("docs\evidence\ANIM-grow-proof-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit $(if ($verdict) { 0 } else { 2 })
