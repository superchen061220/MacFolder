#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D36 施工轮 · 门禁 0 双向证明（独立复检）
#
# 为什么需要这一轮（诚实记录动机）：
#   D36 修的是"展开态内容包络在面板内不等距"（用户：「优化缩放过程中出现的不等距问题」）。
#   项目纪律明写「一个永远失败的夹具与一个永远不会失败的夹具同样危险」——
#   新增的断言**只报绿不足以证明它能抓到缺陷**。本脚本逐个注入破坏、要求**指定断言**报红，
#   再按 sha256 逐字节还原、touch 强制重编译、要求回绿。
#
# 破坏点（每个都必须"能红"，且红的必须是**指定的那一条**）：
#   ① iconOffY 回到收起态口径（贴顶 + 6 DIP）  ⇒ D36「内容包络上下留白相等」必须红
#   ② M 的依据回退为"只按图形"（内容块 → 图形）⇒ D36「边距 == 内容居中偏移」必须红
#   ③ 格内横向偏移 != 面板边距                  ⇒ D36「左右留白相等」必须红
#
# 用法：pwsh -NoProfile -File tools/recheck/d36-gate-proof.ps1
# 退出码：0 = PROOF PASS；2 = PROOF FAIL
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D36-gate-proof-{0}.log" -f $stamp)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

function Sha256([string]$p) {
  if (-not (Test-Path -LiteralPath $p)) { return '<missing>' }
  return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash
}
function Read-Text([string]$p) { return [IO.File]::ReadAllText($p) }
function Write-Text([string]$p, [string]$s) {
  [IO.File]::WriteAllText($p, $s, [Text.UTF8Encoding]::new($false))
}

function Run-Capture([string]$exe, [string[]]$argv, [string]$tag, [string]$wd) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt')
  $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $out = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  $err = if (Test-Path -LiteralPath $e) { [IO.File]::ReadAllText($e, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Code = $p.ExitCode; Out = $out; Err = $err }
}

$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$exePath  = Join-Path $root 'build\bin\MacFolder.exe'
$renderCpp = Join-Path $root 'src\ui\Renderer.cpp'
$layoutCpp = Join-Path $root 'src\ui\LayoutEngine.cpp'

$outDir = Join-Path $env:TEMP 'mf-d36-proof-widget'

function Invoke-WidgetGate([string]$tag) {
  if (Test-Path -LiteralPath $outDir) { Remove-Item -LiteralPath $outDir -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $outDir -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $r = Run-Capture $exePath @(('--test-widget=' + $outDir)) $tag $root
  $rep = Join-Path $outDir 'widget-report.txt'
  $text = if (Test-Path -LiteralPath $rep) { [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8) } else { '' }
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  return [pscustomobject]@{
    Code = $r.Code
    Fails = $fails
    Checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
    FailN = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }
  }
}

function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("d36-proof-build-" + $tag + '.txt')
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $t = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Code = $p.ExitCode; Text = $t }
}

Emit ("=== D36 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

# ---- 破坏点定义：文件 + 原文（必须唯一命中）+ 替换文本 + 期望报红的断言关键字 ----
$points = @(
  @{
    Name = 'P1 iconOffY 回到收起态口径（贴顶 + 6 DIP）'
    File = $renderCpp
    From = '  const float off = (cellH - ContentBlockHeightPx(scale)) * 0.5f;'
    To   = '  const float off = (float)LayoutEngine::kCollapsedTopPadDip * scale;   // BREAK P1'
    Want = '展开态内容上下留白相等'
  },
  @{
    Name = 'P2 M 的依据回退为"只按图形"（内容块 -> 图形）'
    File = $layoutCpp
    From = '  const int ref = (contentH < step) ? contentH : step;   // 内容比格还高时按格算（不产生负边距）'
    To   = '  const int ref = (g < step) ? g : step;   // BREAK P2'
    Want = '边距 == 内容居中偏移'
  },
  @{
    Name = 'P3 格内横向偏移 != 面板边距（左右留白不等）'
    File = $layoutCpp
    From = '  out.cellOffsetPx = cellMarginPx;'
    To   = '  out.cellOffsetPx = cellMarginPx + 3;   // BREAK P3'
    Want = '左右留白相等'
  }
)

$bad = 0
$controlSha = @{}

# ---- 第 0 段：控制组（未破坏）必须全绿 ----
Emit '--- 控制组：未破坏时门禁必须全绿 ---'
$b = Invoke-Build 'ctl'
if ($b.Code -ne 0) { Emit ("  [FAIL] 控制组构建失败 rc={0}" -f $b.Code); $bad++ ; }
$g = Invoke-WidgetGate 'd36-proof-ctl'
Emit ("  test-widget: exit={0} checks={1} fail={2} 非自证FAIL={3}" -f $g.Code, $g.Checks, $g.FailN, $g.Fails.Count)
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 控制组未全绿 —— 后续破坏实验无意义'
  foreach ($f in $g.Fails) { Emit ('      ' + $f) }
  $bad++
} else {
  Emit '  [OK] 控制组全绿'
}
Emit ''

# ---- 逐破坏点：注入 -> 构建 -> 必须报红且命中指定断言 -> 还原 -> 必须回绿 ----
foreach ($pt in $points) {
  Emit ("--- {0} ---" -f $pt.Name)
  $f = $pt.File
  $orig = Read-Text $f
  $shaBefore = Sha256 $f
  $controlSha[$f] = $shaBefore

  $cnt = ([regex]::Matches($orig, [regex]::Escape($pt.From))).Count
  if ($cnt -ne 1) {
    Emit ("  [FAIL] 注入锚点命中 {0} 次（必须恰好 1 次）—— 无法做单变量注入" -f $cnt)
    $bad++; Emit ''; continue
  }
  Write-Text $f ($orig.Replace($pt.From, $pt.To))
  $shaInjected = Sha256 $f
  Emit ("  注入完成：sha256 {0} -> {1}" -f $shaBefore.Substring(0,12), $shaInjected.Substring(0,12))

  $b = Invoke-Build ('p' + [math]::Abs($pt.Name.GetHashCode()))
  if ($b.Code -ne 0) {
    Emit ("  [FAIL] 破坏后构建失败 rc={0}（注入必须是**可编译**的单变量改动）" -f $b.Code)
    Write-Text $f $orig
    $bad++; Emit ''; continue
  }
  Emit '  构建成功'

  $g = Invoke-WidgetGate ('d36-proof-' + [math]::Abs($pt.Name.GetHashCode()))
  $hit = @($g.Fails | Where-Object { $_ -like ('*' + $pt.Want + '*') })
  Emit ("  test-widget: exit={0} checks={1} fail={2} 非自证FAIL={3}" -f $g.Code, $g.Checks, $g.FailN, $g.Fails.Count)
  foreach ($x in $g.Fails) { Emit ('      ' + $x) }
  if ($g.Code -eq 0 -or $g.Fails.Count -eq 0) {
    Emit ("  [FAIL] 破坏未被抓到（门禁仍绿）—— 断言对它不敏感")
    $bad++
  } elseif ($hit.Count -eq 0) {
    Emit ("  [FAIL] 报红了，但**不是指定断言**（期望命中含「{0}」的那条）—— 覆盖错位" -f $pt.Want)
    $bad++
  } else {
    Emit ("  [OK] 破坏被抓到，且命中指定断言（含「{0}」）" -f $pt.Want)
  }

  # 还原：按 sha256 逐字节校对
  Write-Text $f $orig
  $shaAfter = Sha256 $f
  if ($shaAfter -ne $shaBefore) {
    Emit ("  [FAIL] 还原后 sha256 不一致：{0} != {1}" -f $shaAfter, $shaBefore)
    $bad++
  } else {
    Emit '  还原：sha256 逐字节一致'
  }
  (Get-Item $f).LastWriteTime = Get-Date   # touch：强制重编译
  Emit ''
}

# ---- 末段：全部还原后必须回绿 ----
Emit '--- 还原后：门禁必须回绿 ---'
$b = Invoke-Build 'restore'
if ($b.Code -ne 0) { Emit ("  [FAIL] 还原后构建失败 rc={0}" -f $b.Code); $bad++ }
$g = Invoke-WidgetGate 'd36-proof-restore'
Emit ("  test-widget: exit={0} checks={1} fail={2} 非自证FAIL={3}" -f $g.Code, $g.Checks, $g.FailN, $g.Fails.Count)
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 还原后未回绿'
  foreach ($x in $g.Fails) { Emit ('      ' + $x) }
  $bad++
} else {
  Emit '  [OK] 还原后回绿'
}
Emit ''

# ---- 源文件哈希总表（供人工复核"确实逐字节还原"）----
Emit '--- 源文件 sha256（最终态）---'
foreach ($f in @($renderCpp, $layoutCpp)) {
  Emit ("  {0}  {1}" -f (Split-Path $f -Leaf), (Sha256 $f))
}
Emit ''

$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
