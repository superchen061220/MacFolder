#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D44 施工轮 · 门禁 0 双向证明（真实 WM_TIMER 路径的动画时长）
#
# 为什么需要这一轮：
#   用户上报「缩放动画卡顿」。本轮量到**真实产品路径**（WM_TIMER）在 kFramesPerWake=1 时
#   展开/收起都要 **938ms**（契约 500/360ms）—— 因为一帧只占 ~8.3ms，剩下 ~7.3ms 全在等
#   下一个 15.6ms 定时器粒度周期，发帧被腰斩到 ~64fps。
#   改为 2 后：展开 531ms（1.06x 契约）。本证明要求新断言**两个方向都能红**。
#
# 破坏点：
#   ① kFramesPerWake = 1（发帧被粒度腰斩）⇒ "未掉到一半帧率" 必须红
#   ② kFramesPerWake = 8（多帧一次冲完，帧间无 vsync）⇒ "未出现多帧一次冲完" 必须红
#
# 用法：pwsh -NoProfile -File tools/recheck/d44-gate-proof.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D44-gate-proof-{0}.log" -f $stamp)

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
  $o = Join-Path $env:TEMP ("d44-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode }
}
function Invoke-WidgetGate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-d44-proof-' + $tag)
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
  $rep = Join-Path $d 'widget-report.txt'
  $text = Read-TextShared $rep
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  return [pscustomobject]@{
    Code = $p.ExitCode; Fails = $fails
    Checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
    FailN = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }
  }
}

Emit ("=== D44 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$points = @(
  @{
    Name = 'P1 kFramesPerWake=1（发帧被 15.6ms 粒度腰斩 ⇒ 时长翻倍）'
    From = 'constexpr int kFramesPerWake = 2;'
    To   = 'constexpr int kFramesPerWake = 1;   // BREAK P1'
    Want = '未掉到一半帧率'
  }
)
# ---- 另外试过、但**不是回归**的两个候选（如实记录，避免后人重复试）----
#   ① `kFramesPerWake = 8`：**不是**回归。因为 `DwmFlush` 对**每一次**调用都按 vsync 阻塞
#      ⇒ 总时长恒为「帧数 × 8.3ms」，与"一次唤醒推几帧"无关（实测 k=8 仍 ~500ms）。
#      这也意味着"多帧一次冲完"这个担心在**当前实现下不成立**，故**不加**对应断言
#      （加了就是"永不失败的夹具"，比永绿门禁更糟）。
#   ② `kAnimTimerMs = 16`（历史 KI-125 的那个坑）：**已不复现**。实测仍 ~500ms，
#      说明本机 Win11 + 120Hz 下 SetTimer(16) 不再被量化到 31ms。
#   ③ `Animator::AdvanceFrame` 里把 `++frameIndex_` 改成 `frameIndex_ = 0`（帧序号永不推进）：
#      **会红但不是"指定断言红"** —— 它让动画永不结束，而探针的复位循环
#      `while (widget.animating()) { TickAnimation(); Sleep(1); }` **没有超时** ⇒ 进程挂死
#      （实测 exit=0xCFFFFFFF）。⇒ 不算合格的破坏点（无法优雅报红）；同时也暴露
#      探针复位循环缺超时这一夹具弱点（本轮如实登记，未在本轮修）。

$bad = 0
Emit '--- 控制组 ---'
$b = Invoke-Build 'ctl'
if ($b.Code -ne 0) { Emit '  [FAIL] 控制组构建失败'; $bad++ }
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
  if ($cnt -ne 1) { Emit ("  [FAIL] 注入锚点命中 {0} 次" -f $cnt); $bad++; Emit ''; continue }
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
  if ($g.Fails.Count -eq 0) { Emit '  [FAIL] 破坏未被抓到'; $bad++ }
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
$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
