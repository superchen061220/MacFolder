#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D54 施工轮 · 门禁 0 双向证明（"每一帧都能平滑过渡"：节拍从 WM_TIMER 换成 vsync 自走循环）
#
# 用户：「现在动画的效果已经非常不错了，下一步就是优化流畅性了，让它每一帧都能平滑过渡」。
#   实测根因（D54 诊断）：发帧节拍由 WM_TIMER 给 —— 唤醒被 15.6ms 系统定时器粒度量化并漂移，
#   与 120Hz 的 8.33ms 刷新栅格**系统性差拍**（实测平均间隔 9.8~10.4ms）
#   ⇒ 每 ~5 帧就有一帧被显示两个刷新周期 = 眼睛看到的一次"顿"。
#   修法：动画期间**不回消息循环等定时器** —— 定时器只"点火"，之后自走循环逐帧推进，
#   每帧末尾的 DwmFlush() 就是 vsync 节拍源（一刷新一帧）。
#
# 破坏点（单行注入、可编译）：把自走循环换回"唤醒内按时间预算推 2 帧"的旧节拍。
#   期望：D54 新增的**分布**判据报红（长间隔占比 / 均值·刷新），
#   而旧的"平均间隔 ≤14ms"判据**仍绿** —— 这正是本轮要补的盲区（平均量不出抖动）。
#
# ⚠ 本轮第一次门禁 0 用的是「cRefresh 差值 = 上屏保持帧数」：**破坏未被抓到、门禁全绿**
#   ⇒ 查明 cRefresh 是按需合成计数（不是 vblank 计数）⇒ 该判据是假的，已换成间隔分布。
#   这条留痕本身就是"门禁 0 有用"的实证：假判据是被它抓出来的，不是被推理出来的。
#
# 用法：pwsh -NoProfile -File tools/recheck/d54-gate-proof.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D54-gate-proof-{0}.log" -f $stamp)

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
$srcCpp   = Join-Path $root 'src\ui\FolderWindow.cpp'

function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("d54-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode; Log = $o }
}
function Invoke-WidgetGate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-d54-proof-' + $tag)
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 350
  $o = Join-Path $env:TEMP ($tag + '-d54-tw.out.txt')
  $e = Join-Path $env:TEMP ($tag + '-d54-tw.err.txt')
  $p = Start-Process -FilePath $exePath -ArgumentList @(('--test-widget=' + $d)) -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $text = Read-TextShared (Join-Path $d 'widget-report.txt')
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  $dist = @($text -split "`r?`n" | Where-Object { $_ -match '\[D54\]' })
  return [pscustomobject]@{
    Code = $p.ExitCode; Fails = $fails; Dist = $dist
    Checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
    FailN = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }
    ExeSha = (Sha256 $exePath)
  }
}

Emit ("=== D54 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''
Emit '判据说明（D54 新增的**分布**判据；旧判据「平均间隔 ≤14ms」对差拍不敏感，故本轮补上）：'
Emit '  · 抖动率（主）=「发帧间隔 > 1.5 个刷新周期」∧「该间隔内画面确实在动（位移 ≥0.41px）」'
Emit '    的样本占"可见运动样本"的比例 —— 画面明显在动时停发 = 上一张被显示 ≥2 个刷新周期 = 一次"顿"'
Emit '    ⚠ 为什么必须在"长间隔"之外再乘一个"位移可见"：过冲顶点速度≈0、收尾每帧位移 <0.5px 时'
Emit '      按契约"无实质变化不重绘"，那些长间隔是**合法停顿**（本轮真实踩过：修好的版本自己被算红）'
Emit '  · 运动样本间隔中位数（粗）：守"帧率被锁 60fps / 一唤醒一帧"那类回归（中位数会变成 2.0×）'
Emit '  · 位移比 P90（粗）：只挡三周期级的粗暴卡顿（实测对本轮问题不敏感：混着弹簧自身加速曲线）'
Emit ''
Emit '⚠ 本轮判据口径改过两次，两次都是门禁 0/落盘 trace 抓出来的（留痕，免得后人重走）：'
Emit '  ① 「cRefresh 差值 = 上屏保持帧数」：反向破坏下恒为 1、断言全绿 ⇒ 假判据。'
Emit '     独立探针查明 cRefresh 是**按需合成**计数、不是 vblank 计数'
Emit '     （tools/recheck/d54-composition-counter.cpp：桌面静止 300ms 只涨 1）。'
Emit '  ② 「长间隔占比」：把**合法停顿**（过冲顶点/收尾亚像素）算成了抖动 ⇒ 修好的版本自己也红。'
Emit '     落盘逐帧 trace + d54-analyze-traces.py 一看就清楚 ⇒ 加上"位移可见"这一条。'
Emit ''

$point = @{
  Name = 'P1 退回旧节拍：唤醒内按时间预算推 2 帧，其余交给 WM_TIMER'
  From = "        RunAnimationFrameLoop();"
  To   = @"
        // BREAK P1（D54 门禁 0）：退回"唤醒内按 15ms 预算推 2 帧、其余交给 WM_TIMER"的旧节拍
        const double wakeStartMs = anim_.Now();
        while (anim_.running() && (anim_.Now() - wakeStartMs) < 15.0) {
          if (!TickAnimation()) break;
        }
        if (!anim_.running()) KillTimer(hwnd_, kAnimTimerId);
"@
  Want = 'D54'
}

$bad = 0
Emit '--- 控制组（未破坏，应全绿）---'
if ((Invoke-Build 'ctl').Code -ne 0) { Emit '  [FAIL] 控制组构建失败'; $bad++ }
$g = Invoke-WidgetGate 'ctl'
Emit ("  test-widget: exit={0} checks={1} fail={2}  exe={3}" -f $g.Code, $g.Checks, $g.FailN, $g.ExeSha.Substring(0,12))
foreach ($d in $g.Dist) { Emit ('    ' + $d) }
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 控制组未全绿'; foreach ($f in $g.Fails) { Emit ('      ' + $f) }; $bad++
} else { Emit '  [OK] 控制组全绿（说明新判据不是"永远红"）' }
Emit ''

Emit ("--- {0} ---" -f $point.Name)
$orig = Read-Text $srcCpp
$shaBefore = Sha256 $srcCpp
$cnt = ([regex]::Matches($orig, [regex]::Escape($point.From))).Count
if ($cnt -ne 1) { Emit ("  [FAIL] 注入锚点命中 {0} 次（必须恰好 1）" -f $cnt); $bad++ }
else {
  Write-Text $srcCpp ($orig.Replace($point.From, $point.To.TrimEnd()))
  Emit ("  注入完成：sha256 {0} -> {1}" -f $shaBefore.Substring(0,12), (Sha256 $srcCpp).Substring(0,12))
  $b = Invoke-Build 'break'
  if ($b.Code -ne 0) {
    Emit '  [FAIL] 破坏后构建失败'; Write-Text $srcCpp $orig; $bad++
  } else {
    Emit '  构建成功'
    $g2 = Invoke-WidgetGate 'break'
    Emit ("  test-widget: exit={0} checks={1} fail={2}  exe={3}" -f $g2.Code, $g2.Checks, $g2.FailN, $g2.ExeSha.Substring(0,12))
    foreach ($d in $g2.Dist) { Emit ('    ' + $d) }
    foreach ($x in $g2.Fails) { Emit ('      ' + $x) }
    $hit = @($g2.Fails | Where-Object { $_ -like ('*' + $point.Want + '*') })
    if ($g2.Fails.Count -eq 0) { Emit '  [FAIL] 破坏未被抓到（门禁仍绿）—— 断言对它不敏感'; $bad++ }
    elseif ($hit.Count -eq 0) { Emit ("  [FAIL] 报红但非指定断言（期望含「{0}」）" -f $point.Want); $bad++ }
    else { Emit ("  [OK] 破坏被抓到：{0} 条 D54 断言报红（旧「平均间隔 ≤14ms」判据对它不敏感，见上）" -f $hit.Count) }
    # 还原文件并把 mtime 推到"现在"：否则 Ninja 认为无需重建，会拿**破坏版 exe** 报绿（KI-170 的教训）
    Write-Text $srcCpp $orig
    if ((Sha256 $srcCpp) -ne $shaBefore) { Emit '  [FAIL] 还原后 sha256 不一致'; $bad++ }
    else { Emit '  还原：sha256 逐字节一致' }
    (Get-Item $srcCpp).LastWriteTime = Get-Date
  }
}
Emit ''

Emit '--- 还原后（应回绿）---'
if ((Invoke-Build 'restore').Code -ne 0) { Emit '  [FAIL] 还原后构建失败'; $bad++ }
$g3 = Invoke-WidgetGate 'restore'
Emit ("  test-widget: exit={0} checks={1} fail={2}  exe={3}" -f $g3.Code, $g3.Checks, $g3.FailN, $g3.ExeSha.Substring(0,12))
foreach ($d in $g3.Dist) { Emit ('    ' + $d) }
if ($g3.Code -ne 0 -or $g3.Fails.Count -gt 0) {
  Emit '  [FAIL] 还原后未回绿'; foreach ($f in $g3.Fails) { Emit ('      ' + $f) }; $bad++
} else { Emit '  [OK] 还原后回绿' }
Emit ''
Emit ("  FolderWindow.cpp  {0}" -f (Sha256 $srcCpp))
Emit ''
$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
