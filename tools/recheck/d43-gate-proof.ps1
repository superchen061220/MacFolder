#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D43 施工轮 · 门禁 0 双向证明（形变终点 == 静止收起态）
#
# 为什么需要这一轮（诚实记录动机）：
#   用户报「过渡动画不完整，收缩时会到一个大小后立刻变成一格大小，中间无过程」。
#   根因：形变路径与静止路径**各自画一遍同一个终点**，而此前**没有任何断言比对它们**
#     （D38/D39 只验了窗口矩形，没验画面）⇒ 该缺陷一路绿。
#   修法（用户选定 A）：容器几何/半径按形变进度收敛到收起态的块 + 收起端补画标签。
#   项目纪律：「一个永远失败的夹具与一个永远不会失败的夹具同样危险」——
#   新增断言**只报绿不足以证明它能抓到缺陷**。
#
# 破坏点（每个都必须"能红"，且红的必须是**指定的那一条**）：
#   ① 容器不收敛（恒用面板铺满）      ⇒ D43 终点连续性断言必须红（复现用户报的缺陷）
#   ② 容器收敛但坐标减了 origin        ⇒ 静态展开态断言必须红（我踩过的坑）
#   ③ 容器收敛但不画标签              ⇒ 终点断言/白字量必须红（剩余硬切）
#
# 用法：pwsh -NoProfile -File tools/recheck/d43-gate-proof.ps1
# 退出码：0 = PROOF PASS；2 = PROOF FAIL
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D43-gate-proof-{0}.log" -f $stamp)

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
function Read-TextShared([string]$p) {
  # ⚠ 实测教训（本项目 README 已记录，这里同样适用）：进程已 HasExited 但重定向文件句柄
  #   可能尚未完全释放，直接 ReadAllText 会偶发 "being used by another process"
  #   （本轮实测出现过，导致脚本自身抛异常退出）。短重试 + Share 打开。
  for ($i = 0; $i -lt 20; $i++) {
    try {
      if (-not (Test-Path -LiteralPath $p)) { return '' }
      $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
      return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}
function Run-Capture([string]$exe, [string[]]$argv, [string]$tag, [string]$wd) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt')
  $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode; Out = (Read-TextShared $o); Err = (Read-TextShared $e) }
}

$buildCmd  = Join-Path $root 'tools\build-b1.cmd'
$exePath   = Join-Path $root 'build\bin\MacFolder.exe'
$rendCpp   = Join-Path $root 'src\ui\Renderer.cpp'
$outDir    = Join-Path $env:TEMP 'mf-d43-proof-widget'

function Invoke-GateAll([string]$tag) {
  $res = @{}
  foreach ($g in @('test-widget','test-render','test-layout')) {
    $d = Join-Path $env:TEMP ('mf-d43-proof-' + $tag + '-' + $g)
    if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
    New-Item -ItemType Directory -Path $d -Force | Out-Null
    Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 350
    $r = Run-Capture $exePath @(('--' + $g + '=' + $d)) ($tag + '-' + $g) $root
    $rep = Join-Path $d ($g -replace '^test-(.*)$','$1-report.txt')
    $text = if (Test-Path -LiteralPath $rep) { [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8) } else { '' }
    $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
    $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
    $res[$g] = [pscustomobject]@{
      Code = $r.Code; Fails = $fails
      Checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
      FailN = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }
    }
  }
  return $res
}
function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("d43-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $t = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Code = $p.ExitCode; Text = $t }
}

Emit ("=== D43 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$points = @(
  @{
    Name = 'P1 容器不收敛（恒用面板铺满）—— 复现用户报的"硬切"'
    File = $rendCpp
    From = '  if (hasFill && in.morphSingleContent && in.morphT > 0.0) {'
    To   = '  if (false && hasFill && in.morphSingleContent && in.morphT > 0.0) {   // BREAK P1'
    Want = 'D43 形变路径收起端足迹'
  },
  @{
    Name = 'P2 容器收敛但坐标减了 origin（我踩过的坑）'
    File = $rendCpp
    From = '    const D2D1_ROUNDED_RECT panelRR = D2D1::RoundedRect(cr, radiusPx, radiusPx);'
    To   = '    const D2D1_ROUNDED_RECT panelRR = D2D1::RoundedRect(RectF(cr.left - (float)origin.left, cr.top - (float)origin.top, cr.right - (float)origin.left, cr.bottom - (float)origin.top), radiusPx, radiusPx);   // BREAK P2'
    Want = '不透明框'
  },
  @{
    Name = 'P3 容器收敛但不画收起端标签'
    File = $rendCpp
    From = '        const float la = LabelAlphaFor((double)t);'
    To   = '        const float la = 0.0f;   // BREAK P3（不画标签）'
    Want = 'D43 形变路径收起端足迹'
  }
)

$bad = 0

Emit '--- 控制组：未破坏时门禁必须全绿 ---'
$b = Invoke-Build 'ctl'
if ($b.Code -ne 0) { Emit ("  [FAIL] 控制组构建失败 rc={0}" -f $b.Code); $bad++ }
$g = Invoke-GateAll 'ctl'
foreach ($k in $g.Keys) {
  Emit ("  {0}: exit={1} checks={2} fail={3} 非自证FAIL={4}" -f $k, $g[$k].Code, $g[$k].Checks, $g[$k].FailN, $g[$k].Fails.Count)
  if ($g[$k].Code -ne 0 -or $g[$k].Fails.Count -gt 0) {
    Emit ("  [FAIL] {0} 未全绿 —— 后续破坏实验无意义" -f $k); $bad++
    foreach ($f in $g[$k].Fails) { Emit ('      ' + $f) }
  }
}
if ($bad -eq 0) { Emit '  [OK] 控制组三门禁全绿' }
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
  $g = Invoke-GateAll $tag
  $allFails = @()
  foreach ($k in $g.Keys) { $allFails += $g[$k].Fails }
  foreach ($k in $g.Keys) {
    Emit ("  {0}: exit={1} checks={2} fail={3}" -f $k, $g[$k].Code, $g[$k].Checks, $g[$k].FailN)
  }
  $hit = @($allFails | Where-Object { $_ -like ('*' + $pt.Want + '*') })
  foreach ($x in $allFails) { Emit ('      ' + $x) }
  if ($allFails.Count -eq 0) {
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
$g = Invoke-GateAll 'restore'
foreach ($k in $g.Keys) {
  Emit ("  {0}: exit={1} checks={2} fail={3}" -f $k, $g[$k].Code, $g[$k].Checks, $g[$k].FailN)
  if ($g[$k].Code -ne 0 -or $g[$k].Fails.Count -gt 0) {
    Emit ("  [FAIL] {0} 未回绿" -f $k); $bad++
    foreach ($f in $g[$k].Fails) { Emit ('      ' + $f) }
  }
}
Emit ''
Emit '--- 源文件 sha256（最终态）---'
Emit ("  Renderer.cpp  {0}" -f (Sha256 $rendCpp))
Emit ''
$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
