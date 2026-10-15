#requires -Version 7.0
# D32（方案 A：面板格距 = 桌面网格步长）的**双向证明**（门禁 0）。
#
# 为什么必须做（项目纪律；KI-074/080/082/088/092/102/105 同族已 12+ 次）：
#   "一个永远失败的夹具与一个永远不会失败的夹具同样危险"。
#   本轮新增的断言有**两类**，必须分别证明它们真的能红 —— 因为它们防的失败模式不同：
#     破坏 A（公式）：引擎把格步用于格距 → 改成"用旧 pitch"，即 stepX/stepY 不再生效。
#       期望：--test-layout 的 ③b 节报红（尺寸/节距/格子边长），--test-widget 的尺寸断言也红。
#         ⚠ 若只做这一条，**接线断掉**（引擎收到 0）时它照样绿（期望跟着回退值变）。
#     破坏 B（接线）：FolderWindow::TileStepPx 恒返回 false（= 真实失败模式"格步没接进 LayoutInput"）。
#       期望：--test-widget 的"面板格距 == 桌面格步"接线断言报红，而 --test-layout 仍绿
#         （它是纯函数、不碰接线）—— 这正好证明两类断言**各管一段**，缺一不可。
#
# 用法：pwsh -NoProfile -File tools/recheck/prove-d32-grid-step.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$buildCmd = Join-Path $root 'tools\build-b1.cmd'

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Sha256([string]$p) { return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }

function Build {
  $o = Join-Path $env:TEMP 'd32-build.out'; $e = Join-Path $env:TEMP 'd32-build.err'
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', ('"' + $buildCmd + '" Release')) `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
  return $p.ExitCode
}

# 跑三支门禁（与 run-gate.ps1 同一口径：只统计**非自证** FAIL 行）
function Gate([string]$tag) {
  $res = @{}
  foreach ($g in @(
      @{ N = 'layout'; A = '--test-layout'; R = 'layout-report.txt' },
      @{ N = 'widget'; A = '--test-widget'; R = 'widget-report.txt' },
      @{ N = 'render'; A = '--test-render'; R = 'render-report.txt' })) {
    $d = Join-Path $env:TEMP ('mf-d32-' + $tag + '-' + $g.N)
    if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
    New-Item -ItemType Directory -Path $d -Force | Out-Null
    Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
    $o = Join-Path $env:TEMP ($tag + '-' + $g.N + '.out.txt'); $e = Join-Path $env:TEMP ($tag + '-' + $g.N + '.err.txt')
    $p = Start-Process -FilePath $exe -ArgumentList @(($g.A + '=' + $d)) -WorkingDirectory $root `
          -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
    $dl = (Get-Date).AddSeconds(600)
    while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
    $rep = Join-Path $d $g.R
    $text = ''
    for ($i = 0; $i -lt 20; $i++) {
      try { if (Test-Path -LiteralPath $rep) { $text = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8); break } }
      catch { Start-Sleep -Milliseconds 100 }
    }
    $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
    $res[$g.N] = [pscustomobject]@{ Code = $p.ExitCode; Fails = $fails }
  }
  return $res
}

function Show([string]$tag, $r) {
  foreach ($k in @('layout', 'widget', 'render')) {
    Emit ("  {0,-6} exit={1} 非自证FAIL={2}" -f $k, $r[$k].Code, $r[$k].Fails.Count)
    foreach ($f in $r[$k].Fails) { Emit ('      ' + $f) }
  }
}

Emit '=== D32（面板格距 = 桌面网格步）双向证明 ==='
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))

# ---------- 控制组 ----------
$targets = @(
  @{ Path = (Join-Path $root 'src\ui\LayoutEngine.cpp'); Orig = $null; Sha = '' },
  @{ Path = (Join-Path $root 'src\ui\FolderWindow.cpp'); Orig = $null; Sha = '' }
)
foreach ($t in $targets) { $t.Orig = [IO.File]::ReadAllText($t.Path); $t.Sha = Sha256 $t.Path }

Emit ''
Emit '[控制组] 现状 —— 期望：三支门禁全绿'
$rc = Build
Emit ("  build rc={0}" -f $rc)
if ($rc -ne 0) { Emit '  [ABORT] 控制组构建失败'; exit 2 }
$g = Gate 'control'
Show 'control' $g
$greenCells = ($g['layout'].Code -eq 0 -and $g['layout'].Fails.Count -eq 0) -and
              ($g['widget'].Code -eq 0 -and $g['widget'].Fails.Count -eq 0)
if (-not $greenCells) { Emit '  [FAIL] 控制组未全绿 —— 先修它，再做证明'; exit 2 }
Emit '  [OK] 控制组全绿'

# ================= 破坏 A：引擎不再使用格步（公式层）=================
Emit ''
Emit '[破坏 A] LayoutEngine::Compute 把格步清零（= 格距不再按桌面格）'
$pA = $targets[0].Path
$anchorA = '  const int stepX = (in.tileStepX > 0) ? in.tileStepX : 0;'
$nA = ([regex]::Matches($targets[0].Orig, [regex]::Escape($anchorA))).Count
Emit ("  锚点出现次数 = {0}" -f $nA)
if ($nA -ne 1) { Emit '  [ABORT] 锚点不唯一'; exit 2 }
$brokenA = $targets[0].Orig.Replace($anchorA, '  const int stepX = 0;  // SABOTAGE-A: 忽略桌面格步')
$brokenA = $brokenA.Replace('  const int stepY = (in.tileStepY > 0) ? in.tileStepY : 0;',
                            '  const int stepY = 0;  // SABOTAGE-A')
if ($brokenA -eq $targets[0].Orig) { Emit '  [ABORT] 破坏点未命中'; exit 2 }
[IO.File]::WriteAllText($pA, $brokenA, [Text.UTF8Encoding]::new($false))
Emit '  已注入破坏 A'
$rcA = Build
Emit ("  build rc={0}" -f $rcA)
if ($rcA -ne 0) { Emit '  [ABORT] 破坏 A 后无法构建'; [IO.File]::WriteAllText($pA, $targets[0].Orig, [Text.UTF8Encoding]::new($false)); exit 2 }
$gA = Gate 'sabotage-a'
Show 'sabotage-a' $gA
$caughtA = ($gA['layout'].Fails.Count -ge 1) -and ($gA['layout'].Code -ne 0)
Emit $(if ($caughtA) { '  [OK] 破坏 A 被 --test-layout 抓到' } else { '  [FAIL] 破坏 A **未被**抓到 —— 公式层断言是弱断言' })
# 还原 A
[IO.File]::WriteAllText($pA, $targets[0].Orig, [Text.UTF8Encoding]::new($false))
Emit ("  还原 A：sha 一致 = {0}" -f ($(Sha256 $pA) -eq $targets[0].Sha))

# ================= 破坏 B：接线断掉（真机失败模式）=================
Emit ''
Emit '[破坏 B] FolderWindow::TileStepPx 恒返回 false（= 格步没接进 LayoutInput）'
$pB = $targets[1].Path
$anchorB = 'bool FolderWindow::TileStepPx(int* cx, int* cy) const {'
$nB = ([regex]::Matches($targets[1].Orig, [regex]::Escape($anchorB))).Count
Emit ("  锚点出现次数 = {0}" -f $nB)
if ($nB -ne 1) { Emit '  [ABORT] 锚点不唯一'; exit 2 }
$brokenB = $targets[1].Orig.Replace($anchorB, $anchorB + "`n  return false;  // SABOTAGE-B: 接线断掉")
if ($brokenB -eq $targets[1].Orig) { Emit '  [ABORT] 破坏点未命中'; exit 2 }
[IO.File]::WriteAllText($pB, $brokenB, [Text.UTF8Encoding]::new($false))
Emit '  已注入破坏 B'
$rcB = Build
Emit ("  build rc={0}" -f $rcB)
if ($rcB -ne 0) { Emit '  [ABORT] 破坏 B 后无法构建'; [IO.File]::WriteAllText($pB, $targets[1].Orig, [Text.UTF8Encoding]::new($false)); exit 2 }
$gB = Gate 'sabotage-b'
Show 'sabotage-b' $gB
$caughtB = ($gB['widget'].Fails.Count -ge 1) -and ($gB['widget'].Code -ne 0)
Emit $(if ($caughtB) { '  [OK] 破坏 B 被 --test-widget 接线断言抓到' } else { '  [FAIL] 破坏 B **未被**抓到 —— 接线断言是弱断言' })
$layoutStaysGreen = ($gB['layout'].Fails.Count -eq 0)
Emit ("  附带证据：--test-layout 在破坏 B 下仍绿 = {0}（证明两类断言各管一段，不是重复的）" -f $layoutStaysGreen)
# 还原 B
[IO.File]::WriteAllText($pB, $targets[1].Orig, [Text.UTF8Encoding]::new($false))
Emit ("  还原 B：sha 一致 = {0}" -f ($(Sha256 $pB) -eq $targets[1].Sha))

# ---------- 还原后回绿 ----------
Emit ''
Emit '[还原] 重建并复跑 —— 期望：三支门禁全绿'
$rc2 = Build
Emit ("  build rc={0}" -f $rc2)
$g2 = Gate 'restored'
Show 'restored' $g2
$greenAgain = ($g2['layout'].Code -eq 0 -and $g2['layout'].Fails.Count -eq 0) -and
              ($g2['widget'].Code -eq 0 -and $g2['widget'].Fails.Count -eq 0) -and
              ($g2['render'].Code -eq 0 -and $g2['render'].Fails.Count -eq 0)
Emit ("  [ {0} ] 还原后回绿" -f $(if ($greenAgain) { 'OK' } else { 'FAIL' }))

Emit ''
$verdict = ($caughtA -and $caughtB -and $greenAgain -and $layoutStaysGreen)
Emit ("=== PROOF: {0} ===" -f $(if ($verdict) { 'PASS（两类破坏都能红、还原能绿）' } else { 'FAIL' }))
$out = Join-Path $root ("docs\evidence\ANIM-d32-grid-step-proof-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit $(if ($verdict) { 0 } else { 2 })
