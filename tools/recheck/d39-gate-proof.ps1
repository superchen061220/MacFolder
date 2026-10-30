#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D38/D39 施工轮 · 门禁 0 双向证明（独立复检）
#
# 为什么需要这一轮（诚实记录动机）：
#   用户上报「过渡动画不完整，收缩时会到一个大小后立刻变成一格大小，中间无过程」。
#   根因是 GrowRect 的**等比插值到不了非正方形端点**，末段尺寸锁死 + 硬跳。
#   修法（用户选定「B」）= **收起态做成正方形**（边长 = 桌面格口），两端同比 ⇒ 等比自动闭合。
#   项目纪律：「一个永远失败的夹具与一个永远不会失败的夹具同样危险」——
#   新增的断言**只报绿不足以证明它能抓到缺陷**。本脚本逐个注入破坏、要求**指定断言**报红，
#   再按 sha256 逐字节还原、touch 强制重编译、要求回绿。
#
# 破坏点（每个都必须"能红"，且红的必须是**指定的那一条**）：
#   ① 收起态包围盒退回"块 ∪ 标签"（非正方形）⇒ 端点保真断言必须红
#   ② 收起态正方形边长改用面板内部格（kTileStepDip）而非格口 ⇒ D39 包围盒断言必须红
#   ③ 标签宽度不收回包围盒（回到固定的 96 DIP）  ⇒ D39 标签宽度断言必须红
#
# 用法：pwsh -NoProfile -File tools/recheck/d39-gate-proof.ps1
# 退出码：0 = PROOF PASS；2 = PROOF FAIL
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D39-gate-proof-{0}.log" -f $stamp)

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

$buildCmd  = Join-Path $root 'tools\build-b1.cmd'
$exePath   = Join-Path $root 'build\bin\MacFolder.exe'
$layoutCpp = Join-Path $root 'src\ui\LayoutEngine.cpp'
$outDir    = Join-Path $env:TEMP 'mf-d39-proof-widget'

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
    Code = $r.Code; Fails = $fails
    Checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
    FailN = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }
  }
}
function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("d39-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $t = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Code = $p.ExitCode; Text = $t }
}

Emit ("=== D39 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$points = @(
  @{
    Name = 'P1 收起态包围盒退回"块 ∪ 标签"（非正方形 ⇒ 端点保真失效）'
    File = $layoutCpp
    From = '    out.collapsedWidgetRect = ToRect(RectD{(double)sqRect.left, (double)sqRect.top,'
    To   = '    out.collapsedWidgetRect = ToRect(RectD{(double)cBlock.left, (double)cBlock.top,   // BREAK P1'
    Want = '收起态包围盒 = 正方形'
  },
  @{
    Name = 'P2 正方形边长改用面板内部格 kTileStepDip（而非格口）'
    File = $layoutCpp
    From = '    const int sq = anchorPx;   // 正方形边长 = 锚点格口（挂件恰好占桌面一格）'
    To   = '    const int sq = ScaleDip(kTileStepDip, in.dpi);   // BREAK P2'
    Want = '收起态包围盒 = 正方形'
  },
  @{
    Name = 'P3 标签宽度不收回包围盒（回到固定的 96 DIP）'
    File = $layoutCpp
    From = '      cLabel.left = sqRect.left;'
    To   = '      cLabel.left = cLabel.left;   // BREAK P3（不收回）'
    Want = '标签宽度 = 包围盒宽度'
  }
)

$bad = 0

Emit '--- 控制组：未破坏时门禁必须全绿 ---'
$b = Invoke-Build 'ctl'
if ($b.Code -ne 0) { Emit ("  [FAIL] 控制组构建失败 rc={0}" -f $b.Code); $bad++ }
$g = Invoke-WidgetGate 'd39-proof-ctl'
Emit ("  test-widget: exit={0} checks={1} fail={2} 非自证FAIL={3}" -f $g.Code, $g.Checks, $g.FailN, $g.Fails.Count)
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 控制组未全绿 —— 后续破坏实验无意义'
  foreach ($f in $g.Fails) { Emit ('      ' + $f) }
  $bad++
} else { Emit '  [OK] 控制组全绿' }
Emit ''

foreach ($pt in $points) {
  Emit ("--- {0} ---" -f $pt.Name)
  $f = $pt.File
  $orig = Read-Text $f
  $shaBefore = Sha256 $f
  $cnt = ([regex]::Matches($orig, [regex]::Escape($pt.From))).Count
  if ($cnt -ne 1) {
    Emit ("  [FAIL] 注入锚点命中 {0} 次（必须恰好 1 次）" -f $cnt)
    $bad++; Emit ''; continue
  }
  Write-Text $f ($orig.Replace($pt.From, $pt.To))
  Emit ("  注入完成：sha256 {0} -> {1}" -f $shaBefore.Substring(0,12), (Sha256 $f).Substring(0,12))
  $tag = 'p' + [math]::Abs($pt.Name.GetHashCode())
  $b = Invoke-Build $tag
  if ($b.Code -ne 0) {
    Emit ("  [FAIL] 破坏后构建失败 rc={0}（注入必须是**可编译**的单变量改动）" -f $b.Code)
    Write-Text $f $orig; $bad++; Emit ''; continue
  }
  Emit '  构建成功'
  $g = Invoke-WidgetGate ('d39-proof-' + $tag)
  $hit = @($g.Fails | Where-Object { $_ -like ('*' + $pt.Want + '*') })
  Emit ("  test-widget: exit={0} checks={1} fail={2} 非自证FAIL={3}" -f $g.Code, $g.Checks, $g.FailN, $g.Fails.Count)
  foreach ($x in $g.Fails) { Emit ('      ' + $x) }
  if ($g.Code -eq 0 -or $g.Fails.Count -eq 0) {
    Emit '  [FAIL] 破坏未被抓到（门禁仍绿）—— 断言对它不敏感'; $bad++
  } elseif ($hit.Count -eq 0) {
    Emit ("  [FAIL] 报红了，但**不是指定断言**（期望命中含「{0}」的那条）" -f $pt.Want); $bad++
  } else {
    Emit ("  [OK] 破坏被抓到，且命中指定断言（含「{0}」）" -f $pt.Want)
  }
  Write-Text $f $orig
  $shaAfter = Sha256 $f
  if ($shaAfter -ne $shaBefore) {
    Emit ("  [FAIL] 还原后 sha256 不一致：{0} != {1}" -f $shaAfter, $shaBefore); $bad++
  } else { Emit '  还原：sha256 逐字节一致' }
  (Get-Item $f).LastWriteTime = Get-Date
  Emit ''
}

Emit '--- 还原后：门禁必须回绿 ---'
$b = Invoke-Build 'restore'
if ($b.Code -ne 0) { Emit ("  [FAIL] 还原后构建失败 rc={0}" -f $b.Code); $bad++ }
$g = Invoke-WidgetGate 'd39-proof-restore'
Emit ("  test-widget: exit={0} checks={1} fail={2} 非自证FAIL={3}" -f $g.Code, $g.Checks, $g.FailN, $g.Fails.Count)
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 还原后未回绿'
  foreach ($x in $g.Fails) { Emit ('      ' + $x) }
  $bad++
} else { Emit '  [OK] 还原后回绿' }
Emit ''
Emit '--- 源文件 sha256（最终态）---'
Emit ("  LayoutEngine.cpp  {0}" -f (Sha256 $layoutCpp))
Emit ''
$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
