#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D47 施工轮 · 门禁 0 双向证明（展开态不得有"每格小框"）
#
# 用户：「展开后可以不用显示每格的小框」⇒ 删掉展开态每个图标框的 1px 圆角描边。
#
# 为什么要证明：**删掉一个元素**这种事，最危险的失败模式是"断言本来就不敏感"——
#   删错了地方 / 删的其实是别的东西，门禁照样全绿（"永绿"与"永红"同样无用）。
#   故必须证明：把描边**加回去**时，新断言会红。
#
# 破坏点：把描边加回去 ⇒ "D47 展开态每格无描边小框" 必须红
#
# 用法：pwsh -NoProfile -File tools/recheck/d47-gate-proof.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D47-gate-proof-{0}.log" -f $stamp)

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
  $o = Join-Path $env:TEMP ("d47-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode }
}
function Invoke-WidgetGate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-d47-proof-' + $tag)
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

Emit ("=== D47 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$points = @(
  @{
    Name = 'P1 把"每格小框"加回去 ⇒ 必须红（证明删掉的那一处确实被断言守着）'
    From = '        // ---- D47（2026-10-16 用户：「展开后可以不用显示每格的小框」）----'
    To   = '        { brush->SetColor(Rgba(255, 255, 255, 0.16f)); rt->DrawRoundedRectangle(iconRR, brush.Get(), 1.0f); }   // BREAK P1' + "`r`n" + '        // ---- D47（2026-10-16 用户：「展开后可以不用显示每格的小框」）----'
    Want = '无描边小框'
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
  if ($g.Fails.Count -eq 0) { Emit '  [FAIL] 破坏未被抓到（门禁仍绿）—— 断言对它不敏感'; $bad++ }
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
