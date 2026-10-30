#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D55 独立复检 · 补充判定二：D48「水平收敛」忠实复现（B4 的修正版）
#
# 为什么补：D55 主轮的 B4 破坏的是 **垂直**收敛（`*y = followTop`）。跑完读实测读数发现
#   dy 只由 0.349 → 0.106px（扰动 0.24px，阈值 0.6px）⇒ 断言不红 —— 而这**正是作者在
#   b45a47c 提交里预先说明过的**："「去掉垂直收敛」经门禁 0 验证**不是回归**（判据是相对量，
#   该项共模：末帧图标本身也差 0.3%≈0.9px，文字与图标一起偏、相减抵消），故不加对应断言"。
#   ⇒ B4 不是"断言不敏感"，而是**破坏点选错了维度**；同时它**独立确认**了作者那条结论。
#   真正被断言守护的是**水平**收敛（作者双向证明：去掉水平 ⇒ 偏 2.43px ⇒ 报红）。
#   本轮补做：把水平收敛去掉，验证**在 D53/D54 改过 mt/progress 语义之后**该断言是否仍判别。
#
# 用法：pwsh -NoProfile -File tools/recheck/d55-supplement.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D55-supplement-b4h-{0}.log" -f $stamp)
$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$exePath = Join-Path $root 'build\bin\MacFolder.exe'
$src = Join-Path $root 'src\ui\Renderer.cpp'
$pwshExe = (Get-Process -Id $PID).Path

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Sha256([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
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
function Kill-App { Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 400 }
function Invoke-Build([string]$tag) {
  Kill-App
  $o = Join-Path $env:TEMP ("d55s-build-" + $tag + '.txt')
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return $p.ExitCode
}
function Invoke-Widget([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-gate-' + $tag + '-test-widget')
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Kill-App
  $o = Join-Path $env:TEMP ($tag + '-s.out.txt'); $e = Join-Path $env:TEMP ($tag + '-s.err.txt')
  $p = Start-Process -FilePath $exePath -ArgumentList @(('--test-widget=' + $d)) -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $rep = Get-ChildItem $d -Recurse -Filter 'widget-report.txt' | Select-Object -First 1
  $t = if ($rep) { [IO.File]::ReadAllText($rep.FullName, [Text.Encoding]::UTF8) } else { '' }
  $fails = @($t -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $d48 = @($t -split "`r?`n" | Where-Object { $_ -match 'D48 文字相对图标' })
  return [pscustomobject]@{ Code = $p.ExitCode; Fails = $fails; D48 = $d48 }
}

# 破坏：去掉**水平**方向向静止式的收敛（忠实复现 b45a47c 之前的水平行为）
$from = '      *x = centeredNameX + (finalNameX - centeredNameX) * (float)mt;'
$to   = '      *x = centeredNameX;   // BREAK B4h: 去掉水平收敛（= b45a47c 之前的行为）'

Emit ("=== D55 补充判定二：D48 水平收敛忠实复现 at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
$bad = 0
$orig = Read-Text $src; $shaBefore = Sha256 $src
Emit ("锚点：{0}" -f $from)
$cnt = ([regex]::Matches($orig, [regex]::Escape($from))).Count
Emit ("锚点命中 {0} 次（必须 1）" -f $cnt)
if ($cnt -ne 1) { Emit '[FAIL] 锚点不唯一，作废'; $bad++ }
else {
  Emit ''
  Emit '--- 控制组（未破坏）---'
  if ((Invoke-Build 'ctl') -ne 0) { Emit '  [FAIL] 控制组构建失败'; $bad++ }
  $g0 = Invoke-Widget 'd55sctl'
  Emit ("  test-widget exit={0} 非自证FAIL={1}" -f $g0.Code, $g0.Fails.Count)
  foreach ($l in $g0.D48) { Emit ('    ' + $l.Trim()) }
  if ($g0.Fails.Count -gt 0) { Emit '  [FAIL] 控制组未全绿'; $bad++ } else { Emit '  [OK] 控制组全绿' }

  Emit ''
  Emit '--- 破坏：去掉水平收敛 ---'
  Write-Text $src ($orig.Replace($from, $to))
  Emit ("  注入完成 sha256 {0} -> {1}" -f $shaBefore.Substring(0, 12), (Sha256 $src).Substring(0, 12))
  if ((Invoke-Build 'brk') -ne 0) { Emit '  [FAIL] 破坏后构建失败'; Write-Text $src $orig; (Get-Item $src).LastWriteTime = Get-Date; $bad++ }
  else {
    Emit '  构建成功'
    $g1 = Invoke-Widget 'd55sbrk'
    Emit ("  test-widget exit={0} 非自证FAIL={1}" -f $g1.Code, $g1.Fails.Count)
    foreach ($l in $g1.D48) { Emit ('    ' + $l.Trim()) }
    foreach ($f in $g1.Fails) { Emit ('      ' + $f) }
    $hit = @($g1.Fails | Where-Object { $_ -like '*D48 形变末帧文字*' })
    if ($hit.Count -gt 0) { Emit '  [OK] 指定断言（D48 形变末帧文字）如期报红 ⇒ 水平收敛在 D53/D54 之后仍被守护' }
    else { Emit '  [FAIL] 指定断言未报红 ⇒ 水平收敛已失去守护（须登记）'; $bad++ }
    Write-Text $src $orig
    if ((Sha256 $src) -ne $shaBefore) { Emit '  [FAIL] 还原后 sha256 不一致'; $bad++ } else { Emit '  还原：逐字节一致' }
    (Get-Item $src).LastWriteTime = Get-Date
  }
}
Emit ''
Emit '--- 还原后（应回绿）---'
if ((Invoke-Build 'restore') -ne 0) { Emit '  [FAIL] 还原后构建失败'; $bad++ }
$g2 = Invoke-Widget 'd55sres'
Emit ("  test-widget exit={0} 非自证FAIL={1}" -f $g2.Code, $g2.Fails.Count)
foreach ($l in $g2.D48) { Emit ('    ' + $l.Trim()) }
if ($g2.Code -ne 0 -or $g2.Fails.Count -gt 0) { Emit '  [FAIL] 未回绿'; $bad++ } else { Emit '  [OK] 回绿' }
Emit ''
Emit ("  Renderer.cpp {0}" -f (Sha256 $src))
Emit ("=== RESULT: {0}（硬失败 {1}）===" -f $(if ($bad -eq 0) { 'PROOF PASS' } else { 'PROOF FAIL' }), $bad)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($bad -eq 0) { 0 } else { 2 })
