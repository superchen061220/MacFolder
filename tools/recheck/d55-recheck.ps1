#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D55 · 独立复检 —— 覆盖"上一次独立复检之后从未被复检"的全部产品提交
#
# 起因（2026-10-16，用户「检查项目进度和复检状态」→ 选定 A. 完整独立复检）：
#   上一次独立复检 = 2026-10-15 18:28~18:49 的「展开动画轮」报告
#   （docs/evidence/ANIM-recheck-report-20261015.md）。它自述覆盖 dd109df 之后"**全部 6 个**"提交，
#   但 git 事实是 dd109df..HEAD 有 **39 个**触及 src/ 的提交 ⇒ **33 个从未被独立复检**
#   （其中 8 个在该轮之前就漏掉了，25 个在该轮之后）。本轮就是把这一轮补上。
#
# 方法（照 B1 / B2′ / B4k / ANIM 四轮先例，四段式，缺一不可）：
#   ① 全清重建 → **控制组**三支门禁必须全绿（否则后面"报红"没有意义）；
#   ② 逐个注入破坏（注入锚点必须**恰好命中 1 次**）→ 构建必须成功 → **三支门禁全套**必须报红，
#      且**指定断言**出现在 FAIL 行里；
#   ③ 按原文还原 → 源码 sha256 必须**逐字节一致**；
#   ④ 收尾重建 → 三支门禁必须回绿 + `git status --porcelain -- src/` 必须为空。
#   另附三条独立校验（不额外花构建）：
#     I-1 端点帧逐字节对照（anim-lp-000 ↔ 收起态 / anim-lp-100 ↔ 展开完成）——**只作观测**；
#     I-2 每轮断言数记录（防"断言被悄悄删掉"）；
#     I-3 破坏点分两类：Expect=CAUGHT（验"断言真的能抓到"）/ Expect=GAP（**覆盖探针**，
#         预期抓不到 ⇒ 抓到反而是好消息，抓不到则登记为新的覆盖缺口）。
#
# ⚠ 两条本项目实测教训已内建（别再犯）：
#   · 还原源码后必须把 mtime 推到"现在"，否则 Ninja 认为无需重建、门禁对着**破坏版 exe** 报绿（KI-170）；
#   · 构建前先杀残留 MacFolder 进程，否则 LNK1104 链接失败、门禁对着旧二进制下结论（KI-172 记录）。
#
# 用法：pwsh -NoProfile -File tools/recheck/d55-recheck.ps1 [-SkipCleanBuild]
# 退出码：0 = 全部抓到且无缺口；1 = 有覆盖缺口（GAP，须登记）；2 = 破坏未被抓到 / 未回绿 / 还原不一致
param(
  [switch]$SkipCleanBuild,
  [switch]$CheckAnchors
)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root     = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp    = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath  = Join-Path $root ("docs\evidence\D55-recheck-{0}.log" -f $stamp)
$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$runGate  = Join-Path $PSScriptRoot 'run-gate.ps1'
$ninja    = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$exePath  = Join-Path $root 'build\bin\MacFolder.exe'
$pwshExe  = (Get-Process -Id $PID).Path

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
  for ($i = 0; $i -lt 30; $i++) {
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
function Run-Capture([string]$file, [string[]]$argv, [string]$tag) {
  $o = Join-Path $env:TEMP ("d55-" + $tag + '.out.txt')
  $e = Join-Path $env:TEMP ("d55-" + $tag + '.err.txt')
  $p = Start-Process -FilePath $file -ArgumentList $argv -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(1800)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
  return [pscustomobject]@{ Code = $p.ExitCode; Out = (Read-TextShared $o); Err = (Read-TextShared $e) }
}
function Kill-App { Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 350 }

function Invoke-Build([string]$tag) {
  Kill-App
  $r = Run-Capture 'cmd.exe' @('/c', $buildCmd, 'Release') ('build-' + $tag)
  $tail = @($r.Out -split "`r?`n" | Where-Object { $_.Trim().Length -gt 0 } | Select-Object -Last 4)
  return [pscustomobject]@{ Code = $r.Code; Tail = ($tail -join ' / '); ExeSha = (Sha256 $exePath) }
}
function Invoke-Gates([string]$tag) {
  $env:MF_GATE_TAG = $tag
  $r = Run-Capture $pwshExe @('-NoProfile', '-File', $runGate) ('gates-' + $tag)
  $ls = @($r.Out -split "`r?`n")
  $fails = @($ls | Where-Object { $_ -match 'FAIL ' })
  $sums  = @($ls | Where-Object { $_ -match '^--- (test-widget|test-render|test-layout):' })
  return [pscustomobject]@{ Code = $r.Code; Fails = $fails; Sums = $sums }
}
function Compare-Endpoints([string]$gateTag) {
  $d = Join-Path $env:TEMP ('mf-gate-' + $gateTag + '-test-widget')
  if (-not (Test-Path -LiteralPath $d)) { return 'output dir missing' }
  $pairs = @(
    @{ A = 'anim-lp-000.png'; B = 'expand-01-收起态.png';   What = 'p=0 vs 收起态' },
    @{ A = 'anim-lp-100.png'; B = 'expand-03-展开完成.png'; What = 'p=1 vs 展开完成' }
  )
  $out = @()
  foreach ($pr in $pairs) {
    $fa = @(Get-ChildItem -LiteralPath $d -Recurse -Filter $pr.A -ErrorAction SilentlyContinue | Select-Object -First 1)
    $fb = @(Get-ChildItem -LiteralPath $d -Recurse -Filter $pr.B -ErrorAction SilentlyContinue | Select-Object -First 1)
    if ($fa.Count -eq 0 -or $fb.Count -eq 0) { $out += ($pr.What + ' = <缺文件>'); continue }
    $ba = [IO.File]::ReadAllBytes($fa[0].FullName)
    $bb = [IO.File]::ReadAllBytes($fb[0].FullName)
    $diff = 0
    $n = [Math]::Min($ba.Length, $bb.Length)
    for ($i = 0; $i -lt $n; $i++) { if ($ba[$i] -ne $bb[$i]) { $diff++ } }
    if ($ba.Length -eq $bb.Length -and $diff -eq 0) {
      $out += ($pr.What + ' = 逐字节相同（' + $ba.Length + ' 字节）')
    } else {
      $out += ($pr.What + (' = 不同（{0} vs {1} 字节，前 {2} 字节内逐字节差 {3}）' -f $ba.Length, $bb.Length, $n, $diff))
    }
  }
  return ($out -join ' · ')
}

# ============================== 破坏点定义 ==============================
# 每个破坏点都选在**产品路径**上，且对应该窗口内**从未被独立复检**的提交。
# Want = 期望报红的断言（子串匹配 FAIL 行）；Expect = CAUGHT / GAP。
$points = @(
  @{
    Id = 'B1'; Commit = '13824be + KI-124（D54 前置）'; File = 'src\ui\Renderer.cpp'
    From = '      if (pForLabel > 0.02) s.morphContainerAsPanel = true;'
    To   = '      if (false && pForLabel > 0.02) s.morphContainerAsPanel = true;'
    Want = '形变全程容器在场'; Expect = 'CAUGHT'
    Why  = '上一轮复检的 GAP（KI-121）在本提交补了断言 —— 本轮验"补的断言真的能抓"'
  },
  @{
    Id = 'B2'; Commit = 'ef43c5d（KI-172 收起端过冲帧）'; File = 'src\ui\Renderer.cpp'
    From = '  return in.morphReversed && in.morphT < 0.0;'
    To   = '  return false;'
    Want = 'D53b 收起端过冲帧'; Expect = 'CAUGHT'
    Why  = '用户当场发现的回归；其 8x8 亮度指纹断言从未被独立反证'
  },
  @{
    Id = 'B3'; Commit = 'cc82dc4（D50/D51 KI-165 容器夹回窗口）'; File = 'src\ui\Renderer.cpp'
    From = '      if (containerRect.left < 0) containerRect.left = 0;'
    To   = '      if (false && containerRect.left < 0) containerRect.left = 0;'
    Want = 'D51 右侧角落'; Expect = 'CAUGHT'
    Why  = '用户要求"亲自去右侧角落试"才补上的夹具；本破坏即复现"左侧像被裁了一样"'
  },
  @{
    Id = 'B4'; Commit = 'b45a47c（D48 KI-161..163 文字端点）'; File = 'src\ui\Renderer.cpp'
    From = '      *y = followTop + (finalNameTop - followTop) * (float)mt;'
    To   = '      *y = followTop;'
    Want = 'D48 形变末帧文字'; Expect = 'CAUGHT'
    Why  = '破坏"末帧纵向收敛到静止式" ⇒ 复现用户报的"展开停止一瞬间文字小幅移动"'
  },
  @{
    Id = 'B5'; Commit = '1bdd9bd（D24 块在格口内水平居中）'; File = 'src\ui\LayoutEngine.cpp'
    From = '    const int padX = (refPx - in.graphicPx) / 2;'
    To   = '    const int padX = 0;   // BREAK B5: 退回"块贴格口左上"'
    Want = '块在格口内水平居中'; Expect = 'CAUGHT'
    Why  = '最早一个从未复检的用户上报轮（"应该吸附在网格中间而不是右上"）'
  },
  @{
    Id = 'B6'; Commit = '48dae8f（D54 KI-173 自走 vsync 节拍）'; File = 'src\ui\FolderWindow.cpp'
    From = '        RunAnimationFrameLoop();'
    To   = @'
        // BREAK B6（D55 独立复检）：退回"唤醒内按 15ms 预算推 2 帧、其余交给 WM_TIMER"的旧节拍
        const double wakeStartMs = anim_.Now();
        while (anim_.running() && (anim_.Now() - wakeStartMs) < 15.0) {
          if (!TickAnimation()) break;
        }
        if (!anim_.running()) KillTimer(hwnd_, kAnimTimerId);
'@
    Want = 'D54 节拍源'; Expect = 'CAUGHT'
    Why  = '复检窗口内**最新**的一次结构性改动；独立复现其节拍源判据'
  },
  @{
    Id = 'B7'; Commit = '48dae8f（D54 顺带修：WM_PAINT 按当前进度）'; File = 'src\ui\FolderWindow.cpp'
    From = '      UpdateLayeredContent(anim_.running() ? anim_.progress() : 1.0);'
    To   = '      UpdateLayeredContent(1.0);   // BREAK B7: 退回"恒按终态重绘"'
    Want = '(探测项，无期望断言)'; Expect = 'GAP'
    Why  = 'D54 顺带修的隐患（动画中途 WM_PAINT 把终态画进中间态窗口）**没有任何断言** —— 覆盖探针'
  }
)

# ============================== 干跑：锚点核对（-CheckAnchors）==============================
# 为什么要有它：整轮跑一次约半小时，锚点写错（缩进/空白）会白跑。这里先逐点核对"恰好命中 1 次"。
if ($CheckAnchors) {
  $badAnchor = 0
  Write-Output '=== 锚点核对（只读，不改任何文件）==='
  foreach ($pt in $points) {
    $p = Join-Path $root $pt.File
    if (-not (Test-Path -LiteralPath $p)) { Write-Output ("  {0}  [FAIL] 文件不存在: {1}" -f $pt.Id, $pt.File); $badAnchor++; continue }
    $t = [IO.File]::ReadAllText($p)
    $n = ([regex]::Matches($t, [regex]::Escape($pt.From))).Count
    $mark = if ($n -eq 1) { 'OK' } else { 'FAIL' }
    if ($n -ne 1) { $badAnchor++ }
    Write-Output ("  {0}  {1}  {2}  命中 {3} 次" -f $pt.Id, $mark, $pt.File, $n)
  }
  Write-Output ("=== 锚点核对结果: {0} ===" -f $(if ($badAnchor -eq 0) { 'ALL OK' } else { "$badAnchor 个锚点有问题" }))
  exit $(if ($badAnchor -eq 0) { 0 } else { 2 })
}

# ============================== 开头：范围与快照 ==============================
Emit ("=== MacFolder D55 独立复检（覆盖「上次复检之后未复检的产品提交」）at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''
Emit '复检范围（以 git 事实定，不采信自述）：'
Emit '  上一次独立复检 = docs/evidence/ANIM-recheck-report-20261015.md（2026-10-15 18:28~18:49）'
$scope = & git -C $root log --pretty='%h %ad %s' --date=format:'%m-%d %H:%M' 'dd109df..HEAD' -- src/
Emit ("  该边界之后触及 src/ 的产品提交 = {0} 个（上一次复检只覆盖了其中 6 个）" -f @($scope).Count)
Emit ''
Emit '本轮破坏点（全部落在从未独立复检的提交上）：'
foreach ($pt in $points) {
  Emit ("  {0}  [{1}]  {2}  ->  期望：{3}" -f $pt.Id, $pt.Expect, $pt.Commit, $pt.Want)
}
Emit ''

# 记录被改动文件的开工快照（收尾必须逐字节还原）
$files = @($points | ForEach-Object { $_.File } | Sort-Object -Unique)
$snapshot = @{}
foreach ($f in $files) { $snapshot[$f] = Sha256 (Join-Path $root $f) }
Emit '开工快照（源码 sha256，收尾必须逐字节一致）：'
foreach ($f in $files) { Emit ("  {0}  {1}" -f $f, $snapshot[$f]) }
Emit ''
Emit ("工作树（src/）: {0}" -f (@(& git -C $root status --porcelain -- src/) -join ' ; '))
Emit ''

$bad = 0        # 硬失败（破坏未被抓到 / 未回绿 / 还原不一致）
$gaps = 0       # 覆盖缺口（预期抓不到、确实抓不到）

# ============================== ① 全清重建 + 控制组 ==============================
if (-not $SkipCleanBuild) {
  Emit '--- ①-a 全清重建（KI-171：先 clean，确保依赖跟踪与陈旧二进制都不是变量）---'
  if (Test-Path -LiteralPath $ninja) {
    # ⚠ 本轮实测教训（D55）：clean 前**必须先杀残留 MacFolder.exe**，否则
    #   `ninja -t clean` 会在 remove(bin/MacFolder.exe) 上报 "Access is denied" 并 exit=1
    #   （对象文件仍会被清掉，但退出码会让人误判"clean 失败"）。同 KI-170/171/172 一族：
    #   判定构建状态的信号本身必须可信。
    Kill-App
    $r = Run-Capture $ninja @('-C', (Join-Path $root 'build'), '-t', 'clean') 'ninja-clean'
    Emit ("  ninja -t clean: exit={0}" -f $r.Code)
    if ($r.Code -ne 0) { Emit '  [WARN] clean 非 0；若 stderr 为 Access is denied，说明仍有进程占用 exe' }
  } else { Emit '  [WARN] 未找到 ninja，跳过 clean' }
}
Emit '--- ①-b 控制组构建（未注入任何破坏）---'
$b = Invoke-Build 'ctl'
Emit ("  build: exit={0}  exe={1}  {2}" -f $b.Code, $b.ExeSha.Substring(0, 12), $b.Tail)
if ($b.Code -ne 0) { Emit '  [FAIL] 控制组构建失败 —— 复检无法进行'; $bad++ }
Emit '--- ①-c 控制组三支门禁（应全绿）---'
$g = Invoke-Gates 'd55ctl'
foreach ($s in $g.Sums) { Emit ('  ' + $s) }
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit ("  [FAIL] 控制组未全绿（exit={0}，非自证 FAIL 行={1}）" -f $g.Code, $g.Fails.Count)
  foreach ($f in $g.Fails) { Emit ('      ' + $f) }
  $bad++
} else { Emit '  [OK] 控制组全绿（说明下列判据不是"永远红"）' }
Emit ''
Emit ('  I-1 端点帧逐字节对照（观测项）: ' + (Compare-Endpoints 'd55ctl'))
Emit ''

# ============================== ② 逐个破坏点 ==============================
foreach ($pt in $points) {
  Emit ("--- {0} · {1} ---" -f $pt.Id, $pt.Commit)
  Emit ("  破坏理由：{0}" -f $pt.Why)
  $path = Join-Path $root $pt.File
  $orig = Read-Text $path
  $shaBefore = Sha256 $path
  $n = ([regex]::Matches($orig, [regex]::Escape($pt.From))).Count
  if ($n -ne 1) {
    Emit ("  [FAIL] 注入锚点命中 {0} 次（必须恰好 1 次）—— 源码可能已被改动，本点作废" -f $n)
    $bad++
    Emit ''
    continue
  }
  Write-Text $path ($orig.Replace($pt.From, $pt.To.TrimEnd()))
  Emit ("  注入完成：{0} sha256 {1} -> {2}" -f $pt.File, $shaBefore.Substring(0, 12), (Sha256 $path).Substring(0, 12))

  $b2 = Invoke-Build ('break-' + $pt.Id)
  if ($b2.Code -ne 0) {
    Emit ("  [FAIL] 破坏后构建失败（exit={0}）{1}" -f $b2.Code, $b2.Tail)
    Write-Text $path $orig; (Get-Item $path).LastWriteTime = Get-Date
    $bad++
    Emit ''
    continue
  }
  Emit ("  构建成功  exe={0}" -f $b2.ExeSha.Substring(0, 12))

  $g2 = Invoke-Gates ('d55' + $pt.Id)
  foreach ($s in $g2.Sums) { Emit ('  ' + $s) }
  foreach ($f in $g2.Fails) { Emit ('      ' + $f) }

  $hit = @($g2.Fails | Where-Object { $_ -like ('*' + $pt.Want + '*') })
  if ($pt.Expect -eq 'CAUGHT') {
    if ($g2.Fails.Count -eq 0) {
      Emit '  [FAIL] 破坏未被抓到（三支门禁仍全绿）—— 断言对该缺陷不敏感'; $bad++
    } elseif ($hit.Count -eq 0) {
      Emit ("  [FAIL] 报红但**非指定断言**（期望含「{0}」）—— 须判读" -f $pt.Want); $bad++
    } else {
      Emit ("  [OK] 指定断言如期报红：{0} 条命中「{1}」（本轮非自证 FAIL 行共 {2} 条）" -f $hit.Count, $pt.Want, $g2.Fails.Count)
    }
  } else {
    if ($g2.Fails.Count -eq 0) {
      Emit '  [GAP] 覆盖探针：**无任何断言报红** ⇒ 该缺陷可被完整重新引入而门禁无反应（须登记）'; $gaps++
    } else {
      Emit ("  [OK-意外] 覆盖探针被抓到（{0} 条）：比预期好，说明已有断言覆盖它" -f $g2.Fails.Count)
      foreach ($f in $g2.Fails) { Emit ('      ' + $f) }
    }
  }

  # ③ 按原文还原（并推 mtime，遵 KI-170）
  Write-Text $path $orig
  if ((Sha256 $path) -ne $shaBefore) { Emit '  [FAIL] 还原后 sha256 不一致'; $bad++ }
  else { Emit '  还原：sha256 逐字节一致' }
  (Get-Item $path).LastWriteTime = Get-Date
  Emit ''
}

# ============================== ④ 收尾：回绿 + 还原核对 ==============================
Emit '--- ④ 收尾重建（应回绿）---'
$b3 = Invoke-Build 'restore'
Emit ("  build: exit={0}  exe={1}  {2}" -f $b3.Code, $b3.ExeSha.Substring(0, 12), $b3.Tail)
if ($b3.Code -ne 0) { Emit '  [FAIL] 还原后构建失败'; $bad++ }
$g3 = Invoke-Gates 'd55restore'
foreach ($s in $g3.Sums) { Emit ('  ' + $s) }
if ($g3.Code -ne 0 -or $g3.Fails.Count -gt 0) {
  Emit ("  [FAIL] 还原后未回绿（exit={0}）" -f $g3.Code); foreach ($f in $g3.Fails) { Emit ('      ' + $f) }; $bad++
} else { Emit '  [OK] 还原后三支门禁回绿' }
Emit ''
Emit ('  I-1 端点帧逐字节对照（观测项）: ' + (Compare-Endpoints 'd55restore'))
Emit ''

Emit '--- 源码还原总核对（逐字节）---'
$allSame = $true
foreach ($f in $files) {
  $now = Sha256 (Join-Path $root $f)
  $same = ($now -eq $snapshot[$f])
  if (-not $same) { $allSame = $false }
  Emit ("  {0}  {1}  {2}" -f $f, $now, $(if ($same) { '[一致]' } else { '[不一致]' }))
}
$dirty = @(& git -C $root status --porcelain -- src/)
Emit ("  git status --porcelain -- src/ : {0}" -f $(if ($dirty.Count -eq 0) { '干净' } else { $dirty -join ' ; ' }))
if (-not $allSame -or $dirty.Count -gt 0) { Emit '  [FAIL] 工作树未逐字节还原'; $bad++ } else { Emit '  [OK] 工作树逐字节还原' }
Emit ''

$verdict = 'PROOF PASS'
if ($bad -gt 0) { $verdict = 'PROOF FAIL' }
elseif ($gaps -gt 0) { $verdict = 'PROOF PASS（有覆盖缺口，须登记）' }
Emit ("=== RESULT: {0}（硬失败 {1} · 覆盖缺口 {2}）===" -f $verdict, $bad, $gaps)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -gt 0) { 2 } elseif ($gaps -gt 0) { 1 } else { 0 })
