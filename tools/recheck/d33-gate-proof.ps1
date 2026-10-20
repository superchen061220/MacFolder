# D33 门禁 0：证明「无可见回弹」判据**仍抓得到"弹性变大"的回归**。
#
# 为什么必须做：本轮把 ζ 从 0.80（回弹 1.52%）改成 1.0（零回弹），并把 D42 的
# "必须有可辨过冲"断言改成 D33 的"峰值 ≤1.0005"。改判据方向最容易把门禁改瞎 ——
# 必须有反证：**把 ζ 调回 0.80（回弹复活）⇒ D33 必须报红**。
#
# 用法：pwsh -NoProfile -File tools/recheck/d33-gate-proof.ps1
# 退出码：0 = PROOF PASS；2 = PROOF FAIL
param()
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$header = Join-Path $root 'src\ui\Animator.h'
$vsRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D33-gate-proof-{0}.log" -f $stamp)
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Host $s }

$backup = Join-Path $env:TEMP ("d33-animator-backup-{0}.h" -f $stamp)
Copy-Item -LiteralPath $header -Destination $backup -Force

function Build {
  # touch：Copy-Item 还原保留旧 mtime ⇒ ninja 不重建（KI-191 教训）
  (Get-Item -LiteralPath $header).LastWriteTime = Get-Date
  $ninja = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
  if (Test-Path -LiteralPath $ninja) {
    Start-Process -FilePath $ninja -ArgumentList '-C', 'build', '-t', 'clean' -WorkingDirectory $root `
      -Wait -NoNewWindow -RedirectStandardOutput (Join-Path $env:TEMP 'd33-clean.txt') | Out-Null
  }
  $o = Join-Path $env:TEMP 'd33-build.txt'
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList '/c', 'tools\build-b1.cmd' -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $p.WaitForExit()
  return $p.ExitCode
}

function RunWidget {
  $d = Join-Path $env:TEMP ("d33-widget-{0}" -f $stamp)
  if (Test-Path $d) { Remove-Item -LiteralPath $d -Recurse -Force }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $p = Start-Process -FilePath $exe -ArgumentList ("--test-widget=" + $d) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput (Join-Path $d 'o.txt') -RedirectStandardError (Join-Path $d 'e.txt')
  $p.WaitForExit()
  $rep = Join-Path $d 'widget-report.txt'
  $txt = if (Test-Path $rep) { [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8) } else { '' }
  $d33 = @($txt -split "`r?`n" | Where-Object { $_ -match 'D33 弹簧' })
  # 其他失败（与 D33 无关）单独报出 —— 本脚本只判 D33 的双向性，
  #   但必须让读者看见"当次是否还有别的红"，否则会把环境抖动误当成 D33 的结果。
  $other = @($txt -split "`r?`n" | Where-Object {
    $_ -match '^FAIL ' -and $_ -notmatch 'D33 弹簧' -and $_ -notmatch '\[自证\]' })
  return @{ Code = $p.ExitCode; D33 = $d33; Other = $other }
}

Emit ("=== D33 门禁 0（弹性判据双向性）: {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("Animator.h 备份: {0}" -f $backup)
Emit ''

# ---- 控制组：当前源码（ζ=1.0）必须绿 ----
$rc = Build
Emit ("[控制组] 构建 exit={0}" -f $rc)
$ctl = RunWidget
Emit ("[控制组] test-widget exit={0}" -f $ctl.Code)
foreach ($l in $ctl.D33) { Emit ('    ' + $l.Trim()) }
if ($ctl.Other.Count -gt 0) {
  Emit ("[控制组] 另有 {0} 条与 D33 无关的失败（仅如实报出，不影响本证明）：" -f $ctl.Other.Count)
  foreach ($l in ($ctl.Other | Select-Object -First 3)) { Emit ('      ' + $l.Trim()) }
}
# 判据只看 D33 这条断言自身的 OK/FAIL（整体 exit 会被环境抖动污染，见 KI-192）
$ctlOk = (@($ctl.D33 | Where-Object { $_ -match '^\s*OK\s' }).Count -gt 0)
Emit ("[控制组] D33 判定 = {0}（期望 True）" -f $ctlOk)

# ---- 破坏：把 ζ 调回 0.80（回弹复活）----
Emit ''
Emit '--- 破坏点: 把 damping 从 26.08 改回 20.86（ζ=0.80，回弹 +1.52%）---'
$t = [IO.File]::ReadAllText($header)
$t2 = $t -replace 'double damping = 26\.08;', 'double damping = 20.86;   // [BREAK] ζ=0.80 有回弹'
if ($t2 -eq $t) { Emit '锚点未命中 ⇒ PROOF FAIL'; exit 2 }
[IO.File]::WriteAllText($header, $t2, [Text.UTF8Encoding]::new($false))

$rc = Build
Emit ("  构建 exit={0}" -f $rc)
$bad = RunWidget
Emit ("  test-widget exit={0}（期望 != 0）" -f $bad.Code)
$d33red = @($bad.D33 | Where-Object { $_ -match '^FAIL' })
foreach ($l in $bad.D33) { Emit ('    ' + $l.Trim()) }
$caught = ($d33red.Count -gt 0)
Emit ("  D33 报红 = {0}（期望 True）" -f $caught)

# ---- 还原 ----
Copy-Item -LiteralPath $backup -Destination $header -Force
$rc = Build
Emit ''
Emit ("--- 还原后重建 exit={0} ---" -f $rc)
$res = RunWidget
Emit ("还原后 test-widget exit={0}" -f $res.Code)
foreach ($l in $res.D33) { Emit ('    ' + $l.Trim()) }
# 同上：只看 D33 自身是否回到 OK
$restored = (@($res.D33 | Where-Object { $_ -match '^\s*OK\s' }).Count -gt 0)
Emit ("还原后 D33 判定 = {0}（期望 True）" -f $restored)

Emit ''
$ok = $ctlOk -and $caught -and $restored
Emit ("=== RESULT: {0} ===" -f $(if ($ok) { 'PROOF PASS（ζ=1.0 绿 → ζ=0.80 红 → 还原绿）' } else { 'PROOF FAIL' }))
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Host ("log: {0}" -f $logPath)
exit $(if ($ok) { 0 } else { 2 })
