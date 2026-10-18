#requires -Version 7.0
# KI-187 门禁 0 双向证明：「展开后内部任何地方都不收起，只有点外部才收起」。
#
# 用户口径（2026-10-18，两次纠正后定稿）：
#   内部 = 整个面板矩形（圆角不参与）；外部 = 面板矩形之外。
#
# 两个破坏点，各自必须被**指定断言**抓到：
#   B1：把 HitTestPart 里"展开态不认 icon"改回去（icon 判定排在面板前）
#       ⇒ 面板内部点"原块中心"会变 IconTile ⇒ ToggleExpand ⇒ 收起
#       ⇒ 必须报红：KI-187 ②（展开态点原图标位置 → 不收起）
#   B2：把 RebuildPanelShape 改回"面板内缩一个圆角半径"
#       ⇒ 面板四角内侧被判成外部 ⇒ 点角上收起
#       ⇒ 必须报红：KI-187 ③（四角内侧也算内部）
#
# 用法：pwsh -NoProfile -File tools/recheck/ki187-gate-proof.ps1
# 退出码：0 = PROOF PASS；2 = 证明不成立
param()
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$fw = Join-Path $root 'src\ui\FolderWindow.cpp'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ('docs\evidence\KI187-gate-proof-{0}.log' -f $stamp)
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Host $s }   # Write-Host：不进管道，避免污染函数返回值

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

function Get-ExeHash {
  if (-not (Test-Path -LiteralPath $exe)) { return '<缺失>' }
  (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.Substring(0, 16)
}

function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("mf-ki187-build-$tag.out.txt")
  $e = Join-Path $env:TEMP ("mf-ki187-build-$tag.err.txt")
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList '/c', 'tools\build-b1.cmd' `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $null = $p.WaitForExit(900000)
  $p.WaitForExit()
  $txt = Read-TextShared $o
  $ok = ($p.ExitCode -eq 0 -and $txt -match '\[OK\] build succeeded')
  Emit ("    build({0}): exit={1} OK={2} exe={3}" -f $tag, $p.ExitCode, $ok, (Get-ExeHash))
  return $ok
}

function Invoke-Widget([string]$tag) {
  $d = Join-Path $env:TEMP ("mf-ki187-w-" + $tag)
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 300
  $o = Join-Path $env:TEMP ("mf-ki187-w-$tag.out.txt")
  $e = Join-Path $env:TEMP ("mf-ki187-w-$tag.err.txt")
  $p = Start-Process -FilePath $exe -ArgumentList ('--test-widget=' + $d) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $null = $p.WaitForExit(900000)
  $p.WaitForExit()
  $rep = Join-Path $d 'widget-report.txt'
  $text = if (Test-Path -LiteralPath $rep) { Read-TextShared $rep } else { '' }
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  Emit ("    widget({0}): exit={1} checks={2} fail={3} 非自证FAIL={4}" -f `
        $tag, $p.ExitCode, $(if ($sum.Success) { $sum.Groups[1].Value } else { '?' }), `
        $(if ($sum.Success) { $sum.Groups[2].Value } else { '?' }), $fails.Count)
  foreach ($f in $fails) { Emit ('      ' + $f) }
  return [pscustomobject]@{ Green = ($p.ExitCode -eq 0 -and $fails.Count -eq 0); Fails = $fails }
}

function Test-Break([string]$name, [string]$old, [string]$new, [string]$mustFailPattern) {
  Emit ("--- 破坏 {0} ---" -f $name)
  $orig = [IO.File]::ReadAllText($fw)
  if (-not $orig.Contains($old)) {
    Emit '    [!] 破坏锚点没找到（源码已变）⇒ 本证明作废，请更新脚本'
    return $false
  }
  $backup = $orig
  $broken = $orig.Replace($old, $new)
  [IO.File]::WriteAllText($fw, $broken, [Text.UTF8Encoding]::new($false))
  $caught = $false
  try {
    $built = Invoke-Build $name
    if (-not $built) { Emit '    构建失败 ⇒ 破坏无效'; return $false }
    $r = Invoke-Widget $name
    $hit = @($r.Fails | Where-Object { $_ -match $mustFailPattern })
    $caught = ($hit.Count -gt 0)
    Emit ("    指定断言报红 = {0}（匹配 '{1}' 的 FAIL 行 {2} 条）" -f $caught, $mustFailPattern, $hit.Count)
    if (-not $caught) {
      Emit '    实际 FAIL 行（用于判断"破坏是否生效"）：'
      foreach ($f in $r.Fails) { Emit ('      ' + $f) }
    }
  } finally {
    # 还原必须刷新 mtime（用 WriteAllText），否则 Ninja 不重编译 ⇒ 后面跑的是破坏版 exe（KI-170 教训）
    [IO.File]::WriteAllText($fw, $backup, [Text.UTF8Encoding]::new($false))
    Emit '    已还原源码（内容逐字节一致；mtime 已刷新）'
  }
  return $caught
}

Emit ("=== KI-187 门禁 0 双向证明 at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe = {0}" -f $exe)
Emit ''

# ---- ① 基线（必须全绿）----
Emit '--- ① 基线（修复版）---'
if (-not (Invoke-Build 'baseline')) { Emit '=== RESULT: 基线构建失败 ==='; exit 2 }
$r0 = Invoke-Widget 'baseline'
if (-not $r0.Green) {
  Emit '=== RESULT: 基线不绿 ⇒ 证明作废 ==='
  [IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
  exit 2
}
Emit '    基线成立'
Emit ''

# ⚠ 锚点必须是**单行**：本脚本里 here-string 用 LF，而源码是 CRLF ⇒ 多行锚点匹配不上
#   （首版就因此报"锚点没找到"，如实留痕；这也证明"锚点没找到"会正确地判 PROOF FAIL，不会假绿）。
# B1：把 icon 判定**插到最前**（还原成 KI-187 之前的判定顺序）
#   为什么不用 `if (!expanded_) → if (true)`：那样面板中心一带仍可能先命中 Cell，
#   而本轮的判别点是"原块中心"——它落在 icon 锚点格内，只有 icon 前置才会被 IconTile 抢走。
#   实测依据：B1 首版用 if(true) 改法时 widget 全绿（240/0）⇒ 破坏没被触发，不是夹具坏了。
$b1 = Test-Break -name 'B1-icon-order' `
  -old '  if (!expanded_) {' `
  -new '  if (PtInRect(&layout_.icon, ptScreen)) return HitPart::IconTile; if (!expanded_) {' `
  -mustFailPattern 'KI-187 ②'

# ---- ③ 破坏 B2：面板形状退回"内缩圆角" ----
# B2：把"panel ∩ window"改成"内缩一个圆角半径"
$b2 = Test-Break -name 'B2-rounded' `
  -old '(std::max)(pr.left, win.left), (std::max)(pr.top, win.top),' `
  -new '(std::max)(pr.left + 38, win.left), (std::max)(pr.top + 38, win.top),' `
  -mustFailPattern 'KI-187 ③'
Emit ''

# ---- ④ 还原后重建，必须回绿 ----
Emit '--- ④ 还原后重建（必须回绿）---'
$ok = Invoke-Build 'restore'
$r9 = Invoke-Widget 'restore'
$restoreOk = ($ok -and $r9.Green)
Emit ("    还原后回绿 = {0}" -f $restoreOk)
Emit ''

$verdict = if ($b1 -and $b2 -and $restoreOk) { 'PROOF PASS（两处破坏都被指定断言抓到，还原后回绿）' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0} ===" -f $verdict)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($verdict -like 'PROOF PASS*') { 0 } else { 2 })
