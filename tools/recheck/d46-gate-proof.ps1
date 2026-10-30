#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D46 施工轮 · 门禁 0 双向证明（内容始终在容器内）
#
# 用户：「內部和外部的速度可以调整一下，尽量让内部始终在外框里面」。
#   实测（逐帧硬判据）：形变中段**图标顶部越出玻璃框最多 10px**、动画开头**标签越出 22px**，
#   50 帧里 **32 帧越出**。根因不是"容器太小"，而是**容器与内容不同心**（两条轨迹）。
#   修法：先把**内容包络**算出来（与绘制循环共用同一个 `itemBoxAt`），再把容器**撑到包含它**。
#
# 破坏点（可编译的单行改动，且必须让**指定**断言变红）：
#   ① 去掉"按内容包络撑大容器" ⇒ 越出断言必须红（复现用户报的现象）
#   ② 容器完全不收敛（恒铺满窗口）⇒ 越出断言仍应绿，但**起点/终点保真**那组会红
#      —— 用来证明本断言**不是**靠"把容器弄大"蒙混过关的（区分度）
#
# 用法：pwsh -NoProfile -File tools/recheck/d46-gate-proof.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D46-gate-proof-{0}.log" -f $stamp)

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
$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$exePath  = Join-Path $root 'build\bin\MacFolder.exe'
$rendCpp  = Join-Path $root 'src\ui\Renderer.cpp'

function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("d46-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode }
}
function Invoke-WidgetGate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-d46-proof-' + $tag)
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 350
  $o = Join-Path $env:TEMP ($tag + '-tw.out.txt')
  $e = Join-Path $env:TEMP ($tag + '-tw.err.txt')
  $p = Start-Process -FilePath $exePath -ArgumentList @(('--test-widget=' + $d)) -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $text = Read-TextShared (Join-Path $d 'widget-report.txt')
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  return [pscustomobject]@{
    Code = $p.ExitCode; Fails = $fails
    Checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
    FailN = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }
  }
}

Emit ("=== D46 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

# P1：去掉"按包络撑大容器"（把 union 那四行变成空操作）
# P2：容器完全不收敛（起点也不收敛）—— 应让"起点/终点保真"红，而**不是**让越出断言红，
#     以此证明越出断言测的是"包含性"、不是"容器大小"
$points = @(
  @{
    Name = 'P1 去掉"按内容包络撑大容器"⇒ 复现"内容越出外框"'
    From = '        if (eL < (float)containerRect.left) containerRect.left = (LONG)std::floor(eL);'
    To   = '        if (false) containerRect.left = (LONG)std::floor(eL);   // BREAK P1'
    Want = '不越出容器'
  },
  @{
    Name = 'P2 容器完全不收敛（恒铺满窗口）⇒ 应打到"起点/终点保真"而不是"越出"'
    From = '    if (blk.right > blk.left && blk.bottom > blk.top && tt < 0.999) {'
    To   = '    if (false && blk.right > blk.left && blk.bottom > blk.top && tt < 0.999) {   // BREAK P2'
    Want = 'D43 形变路径收起端足迹'
  }
)

$bad = 0
Emit '--- 控制组 ---'
if ((Invoke-Build 'ctl').Code -ne 0) { Emit '  [FAIL] 控制组构建失败'; $bad++ }
$g = Invoke-WidgetGate 'ctl'
Emit ("  test-widget: exit={0} checks={1} fail={2}" -f $g.Code, $g.Checks, $g.FailN)
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 控制组未全绿'; foreach ($f in $g.Fails) { Emit ('      ' + $f) }; $bad++
} else { Emit '  [OK] 控制组全绿' }
Emit ''

foreach ($pt in $points) {
  Emit ("--- {0} ---" -f $pt.Name)
  $orig = Read-Text $rendCpp
  $shaBefore = Sha256 $rendCpp
  $cnt = ([regex]::Matches($orig, [regex]::Escape($pt.From))).Count
  if ($cnt -ne 1) { Emit ("  [FAIL] 注入锚点命中 {0} 次（必须恰好 1）" -f $cnt); $bad++; Emit ''; continue }
  Write-Text $rendCpp ($orig.Replace($pt.From, $pt.To))
  Emit ("  注入完成：sha256 {0} -> {1}" -f $shaBefore.Substring(0,12), (Sha256 $rendCpp).Substring(0,12))
  $tag = 'p' + [math]::Abs($pt.Name.GetHashCode())
  if ((Invoke-Build $tag).Code -ne 0) {
    Emit '  [FAIL] 破坏后构建失败'; Write-Text $rendCpp $orig; $bad++; Emit ''; continue
  }
  Emit '  构建成功'
  $g = Invoke-WidgetGate $tag
  Emit ("  test-widget: exit={0} checks={1} fail={2}" -f $g.Code, $g.Checks, $g.FailN)
  foreach ($x in $g.Fails) { Emit ('      ' + $x) }
  $hit = @($g.Fails | Where-Object { $_ -like ('*' + $pt.Want + '*') })
  if ($g.Fails.Count -eq 0) { Emit '  [FAIL] 破坏未被抓到（门禁仍绿）'; $bad++ }
  elseif ($hit.Count -eq 0) { Emit ("  [FAIL] 报红但非指定断言（期望含「{0}」）" -f $pt.Want); $bad++ }
  else { Emit ("  [OK] 破坏被抓到，且命中指定断言（含「{0}」）" -f $pt.Want) }
  Write-Text $rendCpp $orig
  if ((Sha256 $rendCpp) -ne $shaBefore) { Emit '  [FAIL] 还原后 sha256 不一致'; $bad++ }
  else { Emit '  还原：sha256 逐字节一致' }
  (Get-Item $rendCpp).LastWriteTime = Get-Date
  Emit ''
}

Emit '--- 还原后 ---'
if ((Invoke-Build 'restore').Code -ne 0) { Emit '  [FAIL] 还原后构建失败'; $bad++ }
$g = Invoke-WidgetGate 'restore'
Emit ("  test-widget: exit={0} checks={1} fail={2}" -f $g.Code, $g.Checks, $g.FailN)
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 还原后未回绿'; foreach ($f in $g.Fails) { Emit ('      ' + $f) }; $bad++
} else { Emit '  [OK] 还原后回绿' }
Emit ''
Emit ("  Renderer.cpp  {0}" -f (Sha256 $rendCpp))
Emit ''
$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
