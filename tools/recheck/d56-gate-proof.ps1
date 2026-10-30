#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D56 · D55 复检整改轮 —— 验收与门禁 0 双向证明
#
# 本轮整改三件事（用户裁定）：
#   · KI-176：清零 19 条 warning（首份常驻门禁见 tools/recheck/verify-build-warnings.ps1）
#   · KI-177①：删除 `morphContainerAsPanel` / `morphSuppressContainer` 与**两趟重叠复合分支**
#     （D55 复检证明它不可达且无断言守护）
#   · KI-179：补「动画中途 WM_PAINT 必须按当前进度重绘」的断言（D55 复检的覆盖探针缺口的正解）
#
# 本脚本做四件事：
#   ① 控制组：三支门禁必须全绿（并记录断言数 —— 本轮删了 2 条断言、加了 1 条，应为 236）
#   ② **画面不变**：与 D55 复检时留下的控制组产物逐字节对照（只比**确定性**集合，
#      不确定性集合本轮已量化过：同二进制两遍就有 17 张不同，见 D55-repeatability-*.log）
#   ③ 门禁 0 双向证明 ×2：
#        P1（KI-179）：把 WM_PAINT 处的进度改成恒 1.0 ⇒ 「KI-179 动画中途 WM_PAINT」必须报红
#        P2（KI-177）：把 `if (p > 0.02)` 改成 `if (false)`（= 所有形变帧都走两趟/兜底路径）
#                      ⇒ 必须有断言报红（记录是哪几条）
#   ④ 收尾：按原文还原 → 源码 sha256 逐字节一致 → 重建 → 三支门禁回绿 → `git status -- src/` 干净
#
# 用法：pwsh -NoProfile -File tools/recheck/d56-gate-proof.ps1
# 退出码：0 = 全绿且两个破坏都被抓到；2 = 有环节失败
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D56-gate-proof-{0}.log" -f $stamp)
$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$runGate = Join-Path $PSScriptRoot 'run-gate.ps1'
$exePath = Join-Path $root 'build\bin\MacFolder.exe'
$pwshExe = (Get-Process -Id $PID).Path
$d55Ctl = Join-Path $env:TEMP 'mf-gate-d55ctl-test-widget'   # D55 复检的控制组产物（对照基线）

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Sha256([string]$p) { if (-not (Test-Path -LiteralPath $p)) { return '<missing>' }; (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
function Read-Text([string]$p) { [IO.File]::ReadAllText($p) }
function Write-Text([string]$p, [string]$s) { [IO.File]::WriteAllText($p, $s, [Text.UTF8Encoding]::new($false)) }
function Read-TextShared([string]$p) {
  for ($i = 0; $i -lt 30; $i++) {
    try {
      if (-not (Test-Path -LiteralPath $p)) { return '' }
      $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close(); return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}
function Kill-App { Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 350 }
function Invoke-Build([string]$tag) {
  Kill-App
  $o = Join-Path $env:TEMP ("d56p-build-" + $tag + '.txt')
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(1200)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
  return [pscustomobject]@{ Code = $p.ExitCode; Exe = (Sha256 $exePath) }
}
function Invoke-Gates([string]$tag) {
  $env:MF_GATE_TAG = $tag
  $o = Join-Path $env:TEMP ("d56p-gates-" + $tag + '.out.txt')
  $e = Join-Path $env:TEMP ("d56p-gates-" + $tag + '.err.txt')
  $p = Start-Process -FilePath $pwshExe -ArgumentList @('-NoProfile', '-File', $runGate) -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(1800)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 400 }
  $t = Read-TextShared $o
  return [pscustomobject]@{
    Code = $p.ExitCode
    Sums = @($t -split "`r?`n" | Where-Object { $_ -match '^--- (test-widget|test-render|test-layout):' })
    Fails = @($t -split "`r?`n" | Where-Object { $_ -match 'FAIL ' })
  }
}
function PngHash([string]$dir, [string]$name) {
  $f = Get-ChildItem -LiteralPath $dir -Recurse -Filter $name -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not $f) { return '<缺>' }
  return (Get-FileHash $f.FullName -Algorithm SHA256).Hash.Substring(0, 12)
}

Emit ("=== D56 · D55 复检整改轮 · 验收与门禁 0 at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit '整改项：KI-176（warning 清零 + 常驻门禁）· KI-177①（删除两趟复合与容器归属开关）· KI-179（补 WM_PAINT 断言）'
Emit ''

$files = @('src\ui\Renderer.h', 'src\ui\Renderer.cpp', 'src\ui\FolderWindow.h', 'src\ui\FolderWindow.cpp',
           'src\ui\LayoutEngine.cpp', 'src\probe\ProbeWidget.cpp', 'src\probe\ProbeLayout.cpp')
$snapshot = @{}
Emit '开工快照（源码 sha256，收尾必须逐字节一致）：'
foreach ($f in $files) { $snapshot[$f] = Sha256 (Join-Path $root $f); Emit ("  {0}  {1}" -f $f, $snapshot[$f]) }
Emit ''

$bad = 0
# ============================== ① 控制组 ==============================
Emit '--- ① 控制组：三支门禁（应全绿）---'
$g0 = Invoke-Gates 'd56ctl'
foreach ($s in $g0.Sums) { Emit ('  ' + $s) }
if ($g0.Code -ne 0 -or $g0.Fails.Count -gt 0) {
  Emit ("  [FAIL] 控制组未全绿（exit={0}）" -f $g0.Code); foreach ($f in $g0.Fails) { Emit ('      ' + $f) }; $bad++
} else { Emit '  [OK] 控制组全绿' }
Emit ''

# ============================== ② 画面不变对照 ==============================
Emit '--- ② 画面不变：与 D55 控制组产物逐字节对照（只比确定性集合）---'
Emit ("  基线目录 = {0}" -f $d55Ctl)
$d56Ctl = Join-Path $env:TEMP 'mf-gate-d56ctl-test-widget'
# 确定性集合：D55 重复性实测里 rep1/rep2/ctl 三连跑**逐字节相同**的那些
$det = @('morph-p005.png', 'morph-p010.png', 'morph-p015.png', 'morph-p020.png', 'morph-p025.png',
         'morph-p030.png', 'morph-p050.png', 'anim-lp-000.png', 'anim-lp-100.png',
         'expand-01-收起态.png', 'expand-03-展开完成.png')
$sameN = 0; $diffList = @()
foreach ($n in $det) {
  $a = PngHash $d55Ctl $n; $b = PngHash $d56Ctl $n
  if ($a -eq '<缺>' -or $b -eq '<缺>') { $diffList += ("{0}: 缺（D55={1} D56={2}）" -f $n, $a, $b); continue }
  if ($a -eq $b) { $sameN++ } else { $diffList += ("{0}: {1} -> {2}" -f $n, $a, $b) }
}
Emit ("  确定性集合：{0}/{1} 逐字节相同" -f $sameN, $det.Count)
foreach ($d in $diffList) { Emit ('    [DIFF] ' + $d) }
if ($diffList.Count -gt 0) { Emit '  [FAIL] 画面发生变化（KI-177① 是纯删除，应逐字节不变）'; $bad++ }
else { Emit '  [OK] 确定性集合逐字节不变 ⇒ 删除未改产品画面' }
# 预期消失的产物（段落已删，属**预期**，不是缺陷）
$gone = @('morphsingle-on-p010.png', 'morphsingle-off-p010.png', 'morphsingle-on-p050.png', 'morphsingle-off-p050.png')
$goneOK = 0
foreach ($n in $gone) { if ((PngHash $d56Ctl $n) -eq '<缺>') { $goneOK++ } }
Emit ("  预期消失的对照帧（morphsingle-*）：{0}/{1} 已不再产出（段落已删，属预期）" -f $goneOK, $gone.Count)
Emit ''

# ============================== ③ 门禁 0 双向证明 ==============================
$points = @(
  @{
    Id = 'P1'; What = 'KI-179：WM_PAINT 处改成**恒按终态 1.0**'; File = 'src\ui\FolderWindow.cpp'
    From = '      const double paintProgress = anim_.running() ? anim_.progress() : 1.0;'
    To   = '      const double paintProgress = 1.0;   // BREAK P1（D56 门禁 0）：退回"恒按终态重绘"'
    Want = 'KI-179 动画中途 WM_PAINT'
  },
  @{
    Id = 'P2'; What = 'KI-177：把形变单趟分派条件改成 `false`（所有帧都走两趟/兜底路径）'; File = 'src\ui\Renderer.cpp'
    From = '  if (p > 0.02) {'
    To   = '  if (false) {   // BREAK P2（D56 门禁 0）：关掉单趟分派'
    Want = $null   # 只要**有**断言报红即可（记录是哪几条）
  }
)
foreach ($pt in $points) {
  Emit ("--- ③ {0} · {1} ---" -f $pt.Id, $pt.What)
  $path = Join-Path $root $pt.File
  $orig = Read-Text $path; $sha0 = Sha256 $path
  $n = ([regex]::Matches($orig, [regex]::Escape($pt.From))).Count
  if ($n -ne 1) { Emit ("  [FAIL] 注入锚点命中 {0} 次（必须 1）" -f $n); $bad++; Emit ''; continue }
  Write-Text $path ($orig.Replace($pt.From, $pt.To))
  Emit ("  注入：{0}  sha256 {1} -> {2}" -f $pt.File, $sha0.Substring(0, 12), (Sha256 $path).Substring(0, 12))
  $b = Invoke-Build ('brk-' + $pt.Id)
  if ($b.Code -ne 0) {
    Emit ("  [FAIL] 破坏后构建失败 exit={0}" -f $b.Code)
    Write-Text $path $orig; (Get-Item $path).LastWriteTime = Get-Date; $bad++; Emit ''; continue
  }
  Emit ("  构建成功  exe={0}" -f $b.Exe.Substring(0, 12))
  $g = Invoke-Gates ('d56' + $pt.Id)
  foreach ($s in $g.Sums) { Emit ('  ' + $s) }
  foreach ($f in $g.Fails) { Emit ('      ' + $f) }
  if ($g.Fails.Count -eq 0) { Emit '  [FAIL] 破坏未被抓到（三支门禁全绿）'; $bad++ }
  elseif ($pt.Want -and @($g.Fails | Where-Object { $_ -like ('*' + $pt.Want + '*') }).Count -eq 0) {
    Emit ("  [FAIL] 报红但非指定断言（期望含「{0}」）" -f $pt.Want); $bad++
  } else {
    Emit ("  [OK] 破坏被抓到（{0} 条断言报红{1}）" -f $g.Fails.Count, $(if ($pt.Want) { '，含指定断言' } else { '' }))
  }
  Write-Text $path $orig
  if ((Sha256 $path) -ne $sha0) { Emit '  [FAIL] 还原后 sha256 不一致'; $bad++ } else { Emit '  还原：逐字节一致' }
  (Get-Item $path).LastWriteTime = Get-Date
  Emit ''
}

# ============================== ④ 收尾 ==============================
Emit '--- ④ 收尾：重建 + 三支门禁回绿 + 逐字节还原核对 ---'
$b2 = Invoke-Build 'restore'
Emit ("  build: exit={0}  exe={1}" -f $b2.Code, $b2.Exe.Substring(0, 12))
if ($b2.Code -ne 0) { Emit '  [FAIL] 收尾构建失败'; $bad++ }
$g2 = Invoke-Gates 'd56restore'
foreach ($s in $g2.Sums) { Emit ('  ' + $s) }
if ($g2.Code -ne 0 -or $g2.Fails.Count -gt 0) {
  Emit ("  [FAIL] 收尾未回绿（exit={0}）" -f $g2.Code); foreach ($f in $g2.Fails) { Emit ('      ' + $f) }; $bad++
} else { Emit '  [OK] 三支门禁回绿' }
Emit ''
Emit '--- 源码还原总核对 ---'
$allSame = $true
foreach ($f in $files) {
  $now = Sha256 (Join-Path $root $f); $ok = ($now -eq $snapshot[$f])
  if (-not $ok) { $allSame = $false }
  Emit ("  {0}  {1}" -f $f, $(if ($ok) { '[一致]' } else { '[不一致]' }))
}
$dirty = @(& git -C $root status --porcelain -- src/)
Emit ("  git status --porcelain -- src/ : {0}" -f $(if ($dirty.Count -eq 0) { '干净（改动已提交）' } else { ($dirty -join ' ; ') }))
if (-not $allSame) { Emit '  [FAIL] 源码未逐字节还原'; $bad++ }
Emit ''
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $(if ($bad -eq 0) { 'PASS' } else { 'FAIL' }), $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
