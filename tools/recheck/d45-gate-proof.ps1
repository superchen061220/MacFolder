#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D45 施工轮 · 门禁 0 双向证明（取消帧数锁定 + 发帧节拍）
#
# 用户：「不锁帧率了」。
#   去掉锁帧后暴露/修复了两件事：
#     ① 收起时长回到 **360ms 契约**（锁帧时恒为 ~531ms，慢 39%）；
#     ② 弹簧 ω₀ 标定的口径错误（欠阻尼下用"瞬时残差"判静止 ⇒ 提前停到 ~68% 契约），
#        改为**包络**口径（kOmega0Calibration 6.6384 → 4.60517 = −ln(0.01)，并加 ζ 参数）。
#   同时发现 D44 的"按帧数循环"在取消锁帧后**完全失效**（第二次 Advance 看不到时间前进），
#   改为**按时间预算**循环 ⇒ 帧间隔由 16.7ms(60fps) 回到 ~10ms(≈100fps)。
#
# 破坏点（都必须是**可编译的单行**改动，且能让**指定**断言变红）：
#   ① 退回"一唤醒一帧"（D44 的失效写法）⇒ 平均发帧间隔断言必须红（恢复 16.7ms/60fps）
#   ② 把收起时长改回 ~520ms（模拟"收起被锁成与展开同长"）⇒ 收起时长断言必须红
#
# 用法：pwsh -NoProfile -File tools/recheck/d45-gate-proof.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D45-gate-proof-{0}.log" -f $stamp)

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
$fwinCpp  = Join-Path $root 'src\ui\FolderWindow.cpp'
$animCpp  = Join-Path $root 'src\ui\Animator.cpp'

function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("d45-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode }
}
function Invoke-WidgetGate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-d45-proof-' + $tag)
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

Emit ("=== D45 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$points = @(
  @{
    Name = 'P1 退回"一唤醒一帧"（D44 的失效写法 ⇒ 发帧卡在 60fps）'
    File = 'fwin'
    From = '          if (!TickAnimation()) break;   // 无变化（含"进度未动"）⇒ 不必再空转'
    To   = '          TickAnimation(); break;   // BREAK P1（一唤醒一帧）'
    Want = '平均发帧间隔'
  },
  @{
    Name = 'P2 收起时长改回 ~520ms（模拟"收起被锁成与展开同长"）'
    File = 'anim'
    From = '    case AnimKind::Collapse: return 360;'
    To   = '    case AnimKind::Collapse: return 520;   // BREAK P2'
    Want = '收起时长'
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
  $target = if ($pt.File -eq 'anim') { $animCpp } else { $fwinCpp }
  $orig = Read-Text $target
  $shaBefore = Sha256 $target
  $cnt = ([regex]::Matches($orig, [regex]::Escape($pt.From))).Count
  if ($cnt -ne 1) { Emit ("  [FAIL] 注入锚点命中 {0} 次（必须恰好 1）" -f $cnt); $bad++; Emit ''; continue }
  Write-Text $target ($orig.Replace($pt.From, $pt.To))
  Emit ("  注入完成：sha256 {0} -> {1}" -f $shaBefore.Substring(0,12), (Sha256 $target).Substring(0,12))
  $tag = 'p' + [math]::Abs($pt.Name.GetHashCode())
  if ((Invoke-Build $tag).Code -ne 0) {
    Emit '  [FAIL] 破坏后构建失败'; Write-Text $target $orig; $bad++; Emit ''; continue
  }
  Emit '  构建成功'
  $g = Invoke-WidgetGate $tag
  Emit ("  test-widget: exit={0} checks={1} fail={2}" -f $g.Code, $g.Checks, $g.FailN)
  foreach ($x in $g.Fails) { Emit ('      ' + $x) }
  $hit = @($g.Fails | Where-Object { $_ -like ('*' + $pt.Want + '*') })
  if ($g.Fails.Count -eq 0) { Emit '  [FAIL] 破坏未被抓到（门禁仍绿）'; $bad++ }
  elseif ($hit.Count -eq 0) { Emit ("  [FAIL] 报红但非指定断言（期望含「{0}」）" -f $pt.Want); $bad++ }
  else { Emit ("  [OK] 破坏被抓到，且命中指定断言（含「{0}」）" -f $pt.Want) }
  Write-Text $target $orig
  if ((Sha256 $target) -ne $shaBefore) { Emit '  [FAIL] 还原后 sha256 不一致'; $bad++ }
  else { Emit '  还原：sha256 逐字节一致' }
  (Get-Item $target).LastWriteTime = Get-Date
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
Emit '--- 关键源文件 sha256（最终态）---'
Emit ("  FolderWindow.cpp  {0}" -f (Sha256 $fwinCpp))
Emit ("  Animator.cpp      {0}" -f (Sha256 $animCpp))
Emit ''
$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
