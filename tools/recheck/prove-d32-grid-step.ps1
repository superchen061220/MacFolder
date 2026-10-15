#requires -Version 7.0
# D32（面板格距 = 桌面网格步长；**方形口径**：大框=面板、小框=块、格子都是正方形）双向证明（门禁 0）。
#
# 为什么必须做（项目纪律；KI-074/080/082/088/092/102/105 同族已 12+ 次）：
#   "一个永远失败的夹具与一个永远不会失败的夹具同样危险"。
#   本轮新增/改写的断言有**三类**，防的是**三种不同**的失败模式，必须分别证明能红：
#     破坏 A（公式/取 min）：把"方形格边长 = min(stepX,stepY)"改成直接用 stepX 与 stepY
#       （= 回到轴对齐的 325×452）。期望：--test-layout 的 ③b 方形判据报红。
#     破坏 B（接线）：FolderWindow::TileStepPx 恒返回 0（= 格步没接进 LayoutInput）。
#       期望：--test-widget 的接线断言报红，而 --test-layout 仍绿（纯函数不碰接线）。
#     破坏 C（名称越界守卫）：Renderer::NameLineCapacity 恒返回 2（= 回到"总是两行"）。
#       期望：--test-widget 的"长名称不越出格底"报红（该缺陷在方形格下是实测的：溢出 ~1827 像素）。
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

function Show($r) {
  foreach ($k in @('layout', 'widget', 'render')) {
    Emit ("  {0,-6} exit={1} 非自证FAIL={2}" -f $k, $r[$k].Code, $r[$k].Fails.Count)
    foreach ($f in $r[$k].Fails) { Emit ('      ' + $f) }
  }
}

# 破坏点定义：文件 + 锚点 + 注入行（锚点必须**唯一**，否则 ABORT —— 防"打错地方还以为证明了"）
$sabotages = @(
  @{
    Id = 'A'; Name = '公式/取 min：方形格边长退回"两轴各自用 stepX/stepY"（= 轴对齐 325×452）'
    Path = 'src\ui\LayoutEngine.cpp'
    Anchor = '  int tileStepSq = 0;'
    Inject = @("  int tileStepSq = 0;  // SABOTAGE-A", "  // 破坏：不再取 min，改回两轴各自的值")
    # 把方形那一段替换成"两轴各自"：靠下面的额外替换完成
    Extra = @(
      @{ From = 'cell.top = (LONG)std::floor(panel.t + cellMarginYPx + r * pitch + 0.5);'
         To   = 'cell.top = (LONG)std::floor(panel.t + cellMarginYPx + r * (double)stepY + 0.5);' }
    )
    ExpectRed = 'layout'
  },
  @{
    Id = 'B'; Name = '接线：TileStepPx 恒返回 0（= 格步没接进 LayoutInput）'
    Path = 'src\ui\FolderWindow.cpp'
    Anchor = 'int FolderWindow::TileStepPx() const {'
    Inject = @('int FolderWindow::TileStepPx() const {', '  return 0;  // SABOTAGE-B: 接线断掉')
    ExpectRed = 'widget'
  },
  @{
    Id = 'C'; Name = '名称越界守卫：NameLineCapacity 恒返回 2（= 回到"总是两行"）'
    Path = 'src\ui\Renderer.cpp'
    Anchor = 'int Renderer::NameLineCapacity(int cellH, int iconPx, float scale) {'
    Inject = @('int Renderer::NameLineCapacity(int cellH, int iconPx, float scale) {',
               '  return 2;  // SABOTAGE-C: 恒两行（方形格下会越出格底）')
    ExpectRed = 'widget'
  }
)

Emit '=== D32（面板格距 = 桌面网格步；方形口径）双向证明 ==='
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$state = @{}
foreach ($s in $sabotages) {
  $full = Join-Path $root $s.Path
  $state[$s.Id] = [pscustomobject]@{ Path = $full; Orig = [IO.File]::ReadAllText($full); Sha = (Sha256 $full) }
}

# ---------- 控制组 ----------
Emit '[控制组] 现状 —— 期望：三支门禁全绿'
$rc = Build
Emit ("  build rc={0}" -f $rc)
if ($rc -ne 0) { Emit '  [ABORT] 控制组构建失败'; exit 2 }
$g = Gate 'control'
Show $g
$green = ($g['layout'].Code -eq 0 -and $g['layout'].Fails.Count -eq 0) -and
         ($g['widget'].Code -eq 0 -and $g['widget'].Fails.Count -eq 0)
if (-not $green) { Emit '  [FAIL] 控制组未全绿 —— 先修它，再做证明'; exit 2 }
Emit '  [OK] 控制组全绿'

$caught = @{}
foreach ($s in $sabotages) {
  Emit ''
  Emit ("[破坏 {0}] {1}" -f $s.Id, $s.Name)
  $st = $state[$s.Id]
  $n = ([regex]::Matches($st.Orig, [regex]::Escape($s.Anchor))).Count
  Emit ("  锚点出现次数 = {0}（必须为 1）" -f $n)
  if ($n -ne 1) { Emit '  [ABORT] 锚点不唯一 —— 拒绝在这个状态下做证明'; exit 2 }
  $broken = $st.Orig.Replace($s.Anchor, ($s.Inject -join "`r`n"))
  if ($s.Extra) { foreach ($e in $s.Extra) { $broken = $broken.Replace($e.From, $e.To) } }
  if ($broken -eq $st.Orig) { Emit '  [ABORT] 破坏点未命中'; exit 2 }
  [IO.File]::WriteAllText($st.Path, $broken, [Text.UTF8Encoding]::new($false))
  Emit '  已注入破坏'
  $rcB = Build
  Emit ("  build rc={0}（破坏后仍须能构建）" -f $rcB)
  if ($rcB -ne 0) {
    Emit '  [ABORT] 破坏后无法构建 —— 本组证明不成立（不计入结论）'
    [IO.File]::WriteAllText($st.Path, $st.Orig, [Text.UTF8Encoding]::new($false))
    $caught[$s.Id] = $false
    continue
  }
  $gB = Gate ('sabotage-' + $s.Id)
  Show $gB
  $hit = ($gB[$s.ExpectRed].Fails.Count -ge 1) -and ($gB[$s.ExpectRed].Code -ne 0)
  $caught[$s.Id] = $hit
  Emit $(if ($hit) { "  [OK] 破坏 $($s.Id) 被 --test-$($s.ExpectRed) 抓到" }
         else { "  [FAIL] 破坏 $($s.Id) **未被**抓到 —— 对应断言是弱断言" })
  # 附带证据：破坏 A 不该影响接线层、破坏 C 不该影响几何层
  if ($s.Id -eq 'A') {
    Emit ("  附带：--test-widget 在同组下也算错（同一份几何被两处断言覆盖）= {0}" -f ($gB['widget'].Fails.Count -gt 0))
  }
  if ($s.Id -eq 'C') {
    Emit ("  附带：--test-layout 在破坏 C 下仍绿 = {0}（几何与名称排版是两层）" -f ($gB['layout'].Fails.Count -eq 0))
  }
  [IO.File]::WriteAllText($st.Path, $st.Orig, [Text.UTF8Encoding]::new($false))
  Emit ("  还原：sha 一致 = {0}" -f ($(Sha256 $st.Path) -eq $st.Sha))
}

# ---------- 还原后回绿 ----------
Emit ''
Emit '[还原] 重建并复跑 —— 期望：三支门禁全绿'
$rc2 = Build
Emit ("  build rc={0}" -f $rc2)
$g2 = Gate 'restored'
Show $g2
$greenAgain = ($g2['layout'].Code -eq 0 -and $g2['layout'].Fails.Count -eq 0) -and
              ($g2['widget'].Code -eq 0 -and $g2['widget'].Fails.Count -eq 0) -and
              ($g2['render'].Code -eq 0 -and $g2['render'].Fails.Count -eq 0)
Emit ("  [ {0} ] 还原后回绿" -f $(if ($greenAgain) { 'OK' } else { 'FAIL' }))

Emit ''
$allCaught = ($caught['A'] -and $caught['B'] -and $caught['C'])
$verdict = ($allCaught -and $greenAgain)
Emit ("=== PROOF: {0} ===" -f $(if ($verdict) { 'PASS（三类破坏都能红、还原能绿）' } else { 'FAIL' }))
$out = Join-Path $root ("docs\evidence\ANIM-d32-grid-step-proof-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit $(if ($verdict) { 0 } else { 2 })
