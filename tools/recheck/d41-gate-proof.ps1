#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D41/D42 施工轮 · 门禁 0 双向证明（苹果式弹簧驱动）
#
# 为什么需要这一轮（诚实记录动机）：
#   用户：「能不能完全复刻苹果那样的丝滑效果」⇒ 选"两步都做"。
#   本轮把驱动从"固定时长 + cubic-bezier"换成**物理弹簧**（照搬 wobble/rebound 解析解），
#   并把 ζ 调到苹果区间（0.80 ⇒ 过冲 +1.52%）。
#   项目纪律：「一个永远失败的夹具与一个永远不会失败的夹具同样危险」——
#   新增的断言（时序一致性 / 过冲存在 / 必然收敛）**只报绿不足以证明它能抓到缺陷**。
#
# 破坏点（每个都必须"能红"，且红的必须是**指定的那一条**）：
#   ① 把过冲抹平（`p = min(p, 1.0)`）          ⇒ D42「可辨过冲」必须红
#      —— 这是**最容易被顺手做掉**的改动（"顺手夹一下"），故必须能抓到
#   ② 名称 alpha 退回"另一条时间轴"（二次重映射）⇒ 时序一致性断言必须红
#   ③ 掐帧改成 wobble 的"丢弃时间"            ⇒ 真实路径断言必须红（虚拟时钟下时间被丢）
#
# 用法：pwsh -NoProfile -File tools/recheck/d41-gate-proof.ps1
# 退出码：0 = PROOF PASS；2 = PROOF FAIL
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D41-gate-proof-{0}.log" -f $stamp)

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
$animCpp   = Join-Path $root 'src\ui\Animator.cpp'
$rendCpp   = Join-Path $root 'src\ui\Renderer.cpp'
$outDir    = Join-Path $env:TEMP 'mf-d41-proof-widget'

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
  $o = Join-Path $env:TEMP ("d41-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $t = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Code = $p.ExitCode; Text = $t }
}

Emit ("=== D41/D42 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$points = @(
  @{
    Name = 'P1 把过冲抹平（顺手 p = min(p,1.0)）—— 苹果味退回"平滑停止"'
    File = $animCpp
    From = '  const double p = (v < 0.0) ? 0.0 : ((v > 1.5) ? 1.5 : v);   // 允许过冲到 1.5，超出即夹（防御）'
    To   = '  const double p = (v < 0.0) ? 0.0 : ((v > 1.0) ? 1.0 : v);   // BREAK P1（抹平过冲）'
    Want = '真实路径'   # 抹平过冲后，x=0.8 那条"真实路径"断言先红（实测 1.000 vs 期望 1.015135）
  },
  @{
    Name = 'P2 名称 alpha 退回"另一条时间轴"（对 t 二次重映射）'
    File = $rendCpp
    From = 'float Renderer::NameAlphaFor(double t) {
  if (t <= 0.55) return 0.0f;
  if (t >= 0.80) return 1.0f;
  return (float)((t - 0.55) / 0.25);'
    To   = 'float Renderer::NameAlphaFor(double t) {
  if (t <= 0.40) return 0.0f;   // BREAK P2（另起时间轴）
  if (t >= 0.66) return 1.0f;
  return (float)((t - 0.40) / 0.26);'
    Want = '同相'   # D41 名称 alpha 同相性断言（补上后 P2 才可被抓到）
  },
  @{
    Name = 'P3 掐帧改成 wobble 的"丢弃时间"（虚拟时钟下时间凭空消失）'
    File = $animCpp
    From = '  while (dt > 0.0) {
    const double step = (dt > kMaxDeltaTimeMs) ? kMaxDeltaTimeMs : dt;
    springTimeMs_ += step;
    dt -= step;
  }'
    To   = '  if (dt > kMaxDeltaTimeMs) dt = kMaxDeltaTimeMs;   // BREAK P3（丢弃时间）
  springTimeMs_ += dt;'
    Want = '真实路径'
  }
)

$bad = 0

Emit '--- 控制组：未破坏时门禁必须全绿 ---'
$b = Invoke-Build 'ctl'
if ($b.Code -ne 0) { Emit ("  [FAIL] 控制组构建失败 rc={0}" -f $b.Code); $bad++ }
$g = Invoke-WidgetGate 'd41-proof-ctl'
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
  $g = Invoke-WidgetGate ('d41-proof-' + $tag)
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
$g = Invoke-WidgetGate 'd41-proof-restore'
Emit ("  test-widget: exit={0} checks={1} fail={2} 非自证FAIL={3}" -f $g.Code, $g.Checks, $g.FailN, $g.Fails.Count)
if ($g.Code -ne 0 -or $g.Fails.Count -gt 0) {
  Emit '  [FAIL] 还原后未回绿'
  foreach ($x in $g.Fails) { Emit ('      ' + $x) }
  $bad++
} else { Emit '  [OK] 还原后回绿' }
Emit ''
Emit '--- 源文件 sha256（最终态）---'
Emit ("  Animator.cpp  {0}" -f (Sha256 $animCpp))
Emit ("  Renderer.cpp  {0}" -f (Sha256 $rendCpp))
Emit ''
$verdict = if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0}（失败计 {1}）===" -f $verdict, $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
