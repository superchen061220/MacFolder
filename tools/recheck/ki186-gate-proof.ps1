#requires -Version 7.0
# KI-186 门禁 0 双向证明：OLE 初始化一旦退回 CoInitializeEx，--test-drop 必须报红。
#
# 背景（2026-10-18）：
#   产品真实启动路径此前只做 CoInitializeEx ⇒ RegisterDragDrop 返回 0x8007000E，
#   拖入/拖出在真机上不可用；而 --test-drop 探针自己 OleInitialize 了一次 ⇒ 门禁全绿。
#   修复 = common/Com.h 的 mf::ComScope 改用 OleInitialize，探针不再自己初始化。
#
# 本脚本证明三件事：
#   ① 基线（修复版）：--test-drop 全绿；
#   ② 破坏（把 Com.h 退回 CoInitializeEx）：同一条断言必须报红（门禁 0）；
#   ③ 还原后重建：再次全绿（PROOF PASS）。
#
# 用法：pwsh -NoProfile -File tools/recheck/ki186-gate-proof.ps1
# 退出码：0 = PROOF PASS；2 = 证明不成立
# ⚠ param() 必须是第一条语句（PS 解析规则，见 run-gate.ps1 的同名教训）。
param()
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$comh = Join-Path $root 'src\common\Com.h'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ('docs\evidence\KI186-gate-proof-{0}.log' -f $stamp)
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

# 进程已退出但重定向文件句柄可能尚未释放（run-gate.ps1 实测过的坑）——短重试 + Share 打开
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
  return (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.Substring(0, 16)
}

function Invoke-Build([string]$tag) {
  $o = Join-Path $env:TEMP ("mf-ki186-build-$tag.out.txt")
  $e = Join-Path $env:TEMP ("mf-ki186-build-$tag.err.txt")
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList '/c', 'tools\build-b1.cmd' `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $null = $p.WaitForExit(600000)
  $p.WaitForExit()
  $txt = Read-TextShared $o
  $err = Read-TextShared $e
  Emit ("  build({0}): exit={1} [OK]={2} exe={3}" -f $tag, $p.ExitCode, ($txt -match '\[OK\] build succeeded'), (Get-ExeHash))
  if ($err.Trim().Length -gt 0) { Emit ('  build stderr: ' + ($err.Trim() -replace "`r?`n", ' | ')) }
  return [pscustomobject]@{
    Code = $p.ExitCode
    Ok = ($p.ExitCode -eq 0 -and $txt -match '\[OK\] build succeeded')
    Hash = (Get-ExeHash)
  }
}

function Invoke-Drop([string]$tag) {
  $d = Join-Path $env:TEMP ("mf-ki186-drop-$tag")
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  $o = Join-Path $env:TEMP ("mf-ki186-drop-$tag.out.txt")
  $e = Join-Path $env:TEMP ("mf-ki186-drop-$tag.err.txt")
  $p = Start-Process -FilePath $exe -ArgumentList ('--test-drop=' + $d) `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $null = $p.WaitForExit(600000)
  $p.WaitForExit()
  $rep = Join-Path $d 'b5-drop-report.txt'
  $text = if (Test-Path -LiteralPath $rep) { Read-TextShared $rep } else { '' }
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  $checks = if ($sum.Success) { $sum.Groups[1].Value } else { '?' }
  $failN = if ($sum.Success) { $sum.Groups[2].Value } else { '?' }
  Emit ("  drop({0}): exit={1} checks={2} fail={3} FAIL行={4}" -f $tag, $p.ExitCode, $checks, $failN, $fails.Count)
  foreach ($f in $fails) { Emit ('    ' + $f) }
  return [pscustomobject]@{
    Code = $p.ExitCode
    Fails = $fails
    Text = $text
    Green = ($p.ExitCode -eq 0 -and $fails.Count -eq 0)
    Red = ($p.ExitCode -eq 2 -and $fails.Count -ge 1)
  }
}

Emit ("=== KI-186 门禁 0 双向证明 at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe = {0}" -f $exe)
Emit ("Com.h = {0}" -f $comh)
Emit ''

if (-not (Test-Path -LiteralPath $exe)) {
  Emit 'exe 不存在，先构建再跑本脚本。'
  [IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
  exit 2
}

# ---- ① 基线 ----
Emit '--- ① 基线（修复版：OleInitialize）---'
Emit ("  exe sha256[0..16] = {0}" -f (Get-ExeHash))
$b0 = Invoke-Build 'baseline'
$r0 = Invoke-Drop 'baseline'
$baselineOk = ($b0.Ok -and $r0.Green)
Emit ("  基线成立 = {0}" -f $baselineOk)
Emit ''

if (-not $baselineOk) {
  Emit '=== RESULT: 基线不成立（修复版自己就红）→ 证明作废 ==='
  [IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
  exit 2
}

# ---- ② 破坏：OleInitialize → CoInitializeEx（备份 + finally 保证还原）----
$backup = Join-Path $env:TEMP ("Com.h.ki186-{0}.bak" -f $stamp)
Copy-Item -LiteralPath $comh -Destination $backup -Force
$origHash = (Get-FileHash -LiteralPath $comh -Algorithm SHA256).Hash
$breakCaught = $false
$r1 = $null

try {
  Emit '--- ② 破坏（把 ComScope 退回 CoInitializeEx）---'
  $src = [IO.File]::ReadAllText($comh)
  $broken = $src.Replace('hr = OleInitialize(nullptr);', 'hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);')
  $broken = $broken.Replace('if (owned) OleUninitialize();', 'if (owned) CoUninitialize();')
  if ($broken -eq $src) { throw '破坏替换没有生效（Com.h 的文本可能已变）' }
  [IO.File]::WriteAllText($comh, $broken, [Text.UTF8Encoding]::new($false))

  $b1 = Invoke-Build 'break'
  $r1 = Invoke-Drop 'break'
  $breakCaught = ($b1.Ok -and $r1.Red)
  Emit ("  破坏点被抓到 = {0}" -f $breakCaught)
  # 两条指定断言都应报红：OLE 前置（S_FALSE 变 S_OK）与 RegisterDragDrop
  Emit ("  OLE 前置断言报红 = {0}" -f (@($r1.Fails | Where-Object { $_ -match 'OLE 已由产品启动路径初始化' }).Count -gt 0))
  Emit ("  RegisterDragDrop 断言报红 = {0}" -f (@($r1.Fails | Where-Object { $_ -match 'RegisterDragDrop' }).Count -gt 0))
  Emit ''
} catch {
  Emit ('  破坏阶段异常: ' + $_.Exception.Message)
} finally {
  # ⚠ 必须用 WriteAllText 还原（而不是 Copy-Item）：Copy-Item 会**保留备份的旧 mtime**，
  #   于是 ninja 认为 obj 比头文件新、**根本不重编译** ⇒ "还原后回绿" 会跑在破坏版 exe 上。
  #   （2026-10-18 首跑就踩到：还原后仍报 0x00000000，实测就是没重建。）
  $origText = [IO.File]::ReadAllText($backup)
  [IO.File]::WriteAllText($comh, $origText, [Text.UTF8Encoding]::new($false))
  $restoredHash = (Get-FileHash -LiteralPath $comh -Algorithm SHA256).Hash
  Emit ("--- 还原 Com.h: {0} ---" -f $(if ($restoredHash -eq $origHash) { '内容逐字节一致（mtime 已刷新，强制重建）' } else { '不一致！！' }))
}

# ---- ③ 还原后重建，必须回绿 ----
Emit '--- ③ 还原后重建（必须回绿）---'
$b2 = Invoke-Build 'restore'
$r2 = Invoke-Drop 'restore'
$restoreOk = ($b2.Ok -and $r2.Green)
Emit ("  还原后回绿 = {0}" -f $restoreOk)
Emit ''

$verdict = if ($breakCaught -and $restoreOk) { 'PROOF PASS（破坏被指定断言抓到，还原后回绿）' } else { 'PROOF FAIL' }
Emit ("=== RESULT: {0} ===" -f $verdict)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($verdict -like 'PROOF PASS*') { 0 } else { 2 })
