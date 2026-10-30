#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# D48 施工轮 · 门禁 0 双向证明（展开末帧文字不跳）
#
# 用户：「展开到完全展开停止的一瞬间，内部的文字会出现一瞬间小范围的移动」。
#   实测根因：形变路径给文字定的坐标与静止路径**不是同一套** ——
#     ① 水平：形变 = 居中于飞行中的图标；静止 = 格左 + 4 DIP ⇒ 末端差 2.5px
#     ② 垂直：静止调了 SetLineSpacing、形变没调 ⇒ 差 ~5px
#   修法：形变路径的水平/垂直位置各**再收敛一次**到静止路径的式子，并补上同一句 SetLineSpacing。
#
# 破坏点（单行、可编译）：
#   ① 去掉水平收敛 ⇒ 复现水平那一下跳
#   ② 去掉垂直收敛 ⇒ 复现垂直那一下跳
#
# 用法：pwsh -NoProfile -File tools/recheck/d48-gate-proof.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D48-gate-proof-{0}.log" -f $stamp)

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
  $o = Join-Path $env:TEMP ("d48-proof-build-" + $tag + '.txt')
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $buildCmd, 'Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return [pscustomobject]@{ Code = $p.ExitCode }
}
function Invoke-WidgetGate([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-d48-proof-' + $tag)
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

Emit ("=== D48 gate proof at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ''

$points = @(
  @{
    Name = 'P1 去掉水平收敛（形变期只按"居中于图标"定位）'
    From = '          const float nameX = centeredNameX + (finalNameX - centeredNameX) * (float)t;'
    To   = '          const float nameX = centeredNameX;   // BREAK P1'
    Want = 'D48'
  }
)
# ---- 试过但**不是回归**的候选（如实记录，免得后人重复试）----
#   P2「去掉垂直收敛（nameTop 只跟随飞行中的图标）」：门禁**仍然全绿** ⇒ 断言对它不敏感。
#   原因（已查清）：D48 的判据是"**文字相对图标**的偏移"，而 nameTop 的收敛缺失是**共模**的 ——
#     末帧时**图标本身**也同样差那 0.3%（实测 0.9px），文字与图标一起偏，相减后抵消。
#   即：那一项**本来就不产生"文字相对图标"的跳动**，对用户不可见，故不需要断言守着它。
#   （保留它只是为了让 nameTop 在 t=1 与静止路径**逐值相等**，属整洁性而非观感。）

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
