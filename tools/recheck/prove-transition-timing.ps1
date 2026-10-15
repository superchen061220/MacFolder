#requires -Version 7.0
# 「缓慢缩放」契约变更（D30 / UI-v6 §7）的**门禁 0 双向证明**。
#
# 为什么要单独一支：本次改的是**契约数值**（展开 300ms→500ms、曲线 (.16,1,.3,1)→(.4,0,.2,1)），
#   而探针里那批断言的期望值**同步改了** —— 改期望值=改门禁，故必须证明"改坏产品必须报红"，
#   否则无人能区分"断言真在守护契约"与"断言被改成了永远绿"（KI-092/KI-102 同族教训）。
#
# 两个方向的破坏（都打在 Animator 的**产品分派**上，不是打在探针里）：
#   ① 时长：Expand `return 500;` → `return 300;`（回到旧契约）⇒ 时长类断言必须报红
#   ② 曲线：Expand `EaseWith(t, 0.4, 0.0, 0.2, 1.0)` → 旧的 `(t, 0.16, 1.0, 0.3, 1.0)`
#      ⇒ 4 个独立复算点 + 真实路径（Start+AdvanceTo）的断言必须报红
#
# 用法：pwsh -NoProfile -File tools/recheck/prove-transition-timing.ps1
# 退出码：0 = 两个破坏都抓到且还原回绿；2 = 未抓到或未回绿
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\B7c-D30-proof-{0}.log" -f $stamp)
$anim = Join-Path $root 'src\ui\Animator.cpp'
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$buildCmd = Join-Path $root 'tools\build-b1.cmd'

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Sha256([string]$p) { return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
function Read-TextShared([string]$p) {
  for ($i = 0; $i -lt 20; $i++) {
    try {
      if (-not (Test-Path -LiteralPath $p)) { return '' }
      $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close(); return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}
function Run-Capture([string]$exe, [string[]]$argv, [string]$tag, [string]$wd) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt'); $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  while (-not $p.HasExited) { Start-Sleep -Milliseconds 300 }
  Start-Sleep -Milliseconds 120
  return [pscustomobject]@{ Code = $p.ExitCode; Out = (Read-TextShared $o); Err = (Read-TextShared $e) }
}
function Build([string]$tag) {
  $b = Run-Capture 'cmd.exe' @('/c', ('"' + $buildCmd + '" Release')) ($tag + '-build') $root
  return $b.Code
}
function WidgetFails([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-d30-' + $tag)
  if (Test-Path $d) { Remove-Item $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $r = Run-Capture $exe @(('--test-widget=' + $d)) $tag $root
  $txt = Read-TextShared (Join-Path $d 'widget-report.txt')
  $fails = @($txt -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  return [pscustomobject]@{ Code = $r.Code; Fails = $fails }
}

Emit '# D30（缓慢缩放）契约变更 · 门禁 0 双向证明'
Emit '命令: pwsh -NoProfile -File tools/recheck/prove-transition-timing.ps1'
Emit ("环境: PowerShell {0}" -f $PSVersionTable.PSVersion)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

$orig = [IO.File]::ReadAllText($anim)
$origSha = Sha256 $anim

Emit ''
Emit '## 控制组（新契约，必须全绿）'
$rc = Build 'd30-ctl'
$g0 = WidgetFails 'ctl'
Emit ("  构建 exit={0}  --test-widget exit={1} 非自证 FAIL={2}" -f $rc, $g0.Code, $g0.Fails.Count)
foreach ($f in $g0.Fails) { Emit ('    | ' + $f.Trim()) }
$ctlGreen = ($rc -eq 0) -and ($g0.Code -eq 0) -and ($g0.Fails.Count -eq 0)
Emit ("  控制组: {0}" -f ($(if ($ctlGreen) { '全绿' } else { 'FAIL（基线不绿，后续判定无效）' })))
if (-not $ctlGreen) { Emit '结论: fail'; exit 2 }

$results = @()

# ---- ① 时长破坏：500 → 300 ----
Emit ''
Emit '## ① 破坏：展开时长退回 300ms'
$needle = 'case AnimKind::Expand: return 500;'
$hits = ([regex]::Matches($orig, [regex]::Escape($needle))).Count
Emit ("  锚点命中 {0} 次" -f $hits)
if ($hits -ne 1) { Emit '  ANCHOR-MISS'; $results += $false } else {
  [IO.File]::WriteAllText($anim, $orig.Replace($needle, 'case AnimKind::Expand: return 300;   // DELIBERATE-BREAK'), [Text.UTF8Encoding]::new($false))
  $rc = Build 'd30-b1'
  $g = WidgetFails 'b1'
  Emit ("  构建 exit={0}  --test-widget exit={1} 非自证 FAIL={2}" -f $rc, $g.Code, $g.Fails.Count)
  foreach ($f in $g.Fails) { Emit ('    | ' + $f.Trim()) }
  $hit = @($g.Fails | Where-Object { $_ -match '展开时长 = 500ms' }).Count -ge 1
  $ok = ($g.Code -ne 0) -and $hit
  Emit ("  结论: {0}" -f ($(if ($ok) { 'pass（时长断言如期报红）' } else { 'FAIL（未抓到）' })))
  $results += $ok
}
[IO.File]::WriteAllText($anim, $orig, [Text.UTF8Encoding]::new($false))
Emit ("  还原 sha256 一致={0}" -f ((Sha256 $anim) -eq $origSha))

# ---- ② 曲线破坏：新曲线 → 旧曲线 ----
Emit ''
Emit '## ② 破坏：展开曲线退回 cubic-bezier(.16,1,.3,1)'
$needle2 = 'case AnimKind::Expand: return EaseWith(t, 0.4, 0.0, 0.2, 1.0);'
$hits2 = ([regex]::Matches($orig, [regex]::Escape($needle2))).Count
Emit ("  锚点命中 {0} 次" -f $hits2)
if ($hits2 -ne 1) { Emit '  ANCHOR-MISS'; $results += $false } else {
  [IO.File]::WriteAllText($anim, $orig.Replace($needle2, 'case AnimKind::Expand: return EaseWith(t, 0.16, 1.0, 0.3, 1.0);   // DELIBERATE-BREAK'), [Text.UTF8Encoding]::new($false))
  $rc = Build 'd30-b2'
  $g = WidgetFails 'b2'
  Emit ("  构建 exit={0}  --test-widget exit={1} 非自证 FAIL={2}" -f $rc, $g.Code, $g.Fails.Count)
  foreach ($f in @($g.Fails | Select-Object -First 8)) { Emit ('    | ' + $f.Trim()) }
  # ⚠ 期望命中的是**真实路径**断言（Start+AdvanceTo），不是静态求解器那 4 条：
  #   后者显式传了曲线参数（`EaseWith(x, .4,0,.2,1)`），测的是**求解器**，与产品分派无关
  #   ⇒ 把产品分派改回旧曲线时它们**照旧全绿**（首轮实测就是这样）。真正抓破坏的是
  #   "真实路径"那 4 条（KI-082「断言没触达被测机制」的防线）。这一区分必须留在脚本里。
  $hit = @($g.Fails | Where-Object { $_ -match '真实路径 展开 @ x=' }).Count -ge 1
  $ok = ($g.Code -ne 0) -and $hit
  Emit ("  结论: {0}" -f ($(if ($ok) { 'pass（真实路径的曲线断言如期报红）' } else { 'FAIL（未抓到）' })))
  $results += $ok
}
[IO.File]::WriteAllText($anim, $orig, [Text.UTF8Encoding]::new($false))
$restored = (Sha256 $anim) -eq $origSha
Emit ("  还原 sha256 一致={0}" -f $restored)
(Get-Item -LiteralPath $anim).LastWriteTime = Get-Date

Emit ''
Emit '## 还原后回绿'
$rc = Build 'd30-back'
$g = WidgetFails 'back'
Emit ("  构建 exit={0}  --test-widget exit={1} 非自证 FAIL={2}" -f $rc, $g.Code, $g.Fails.Count)
$greenBack = ($rc -eq 0) -and ($g.Code -eq 0) -and ($g.Fails.Count -eq 0)
Emit ("  回绿={0}" -f $greenBack)

Emit '--- 原始输出结束 ---'
# ⚠ 首轮曾把这里写成 `-not ($results | Where-Object { -not $_ })` —— 那在"有真有假"时
#   会算出 $true（**结论假绿**），而日志里明明有一行 [FAIL]。夹具自身的这种"静默假绿"
#   正是本项目反复警惕的一类（KI-074/080/092）。改成显式判"是否含 false"。
$allOk = -not (@($results) -contains $false)
$verdict = $allOk -and $restored -and $greenBack
foreach ($r in $results) { Emit ("  [{0}] 破坏点" -f ($(if ($r) { 'PASS' } else { 'FAIL' }))) }
Emit ("还原一致={0} 回绿={1}" -f $restored, $greenBack)
Emit ("结论: {0}" -f ($(if ($verdict) { 'pass（时长与曲线两个方向的破坏都必红 · 还原必绿）' } else { 'fail（登记 known-issues）' })))

$dir = Split-Path $logPath -Parent
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $logPath)
if ($verdict) { exit 0 }
exit 2
