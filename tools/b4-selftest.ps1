#requires -Version 7.0
# B4 自检（切片 1：LayoutEngine + --test-layout）
# 用法：pwsh -NoProfile -File tools/b4-selftest.ps1
# 退出码：0 = 全过；2 = 有失败项
#
# 本脚本的两端可反证性（门禁 0）：
#   · 正向：--test-layout 必须 exit 0 且报告含「结论: pass」；
#   · 负向：--test-layout-break（探针内建的"故意用错期望值"模式）必须 exit ≠ 0
#     且报告含 FAIL —— 证明这套判定表**真的会红**，而不是永远绿。
#   ⚠ 教训（KI-053 同族）：函数内 `$bad++` 会变成局部变量，父作用域永远 0 → 必须 `$script:bad`。

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path $PSScriptRoot -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$evDir = Join-Path $root 'docs\evidence'

if (-not (Test-Path -LiteralPath $exe)) { Write-Output "FAIL 找不到 exe: $exe"; exit 2 }

$script:bad = 0
function Check([string]$name, [bool]$cond, [string]$detail = '') {
  if ($cond) { Write-Output ("OK   {0,-52} {1}" -f $name, $detail) }
  else { $script:bad++; Write-Output ("FAIL {0,-52} {1}" -f $name, $detail) }
}

function RunProbe([string[]]$argv) {
  # GUI 子系统的 exe：仍用 Start-Process + 重定向（不要走管道，ACP=936 会乱码）；
  # 且**不用 -Wait**（KI-073：会等后代进程），只等直接子进程 + 硬超时。
  $o = Join-Path $env:TEMP ('mf-b4-out-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.txt')
  $e = Join-Path $env:TEMP ('mf-b4-err-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(180)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 200 }
  if (-not $p.HasExited) { try { $p.Kill($true) } catch { }; Remove-Item $o, $e -Force -ErrorAction SilentlyContinue; return 124 }
  Remove-Item $o, $e -Force -ErrorAction SilentlyContinue
  return $p.ExitCode
}

Write-Output '--- B4 自检（切片 1：几何/分页/DPI/边缘避让） ---'

# ---------- ① 正向：判定表必须 pass ----------
$okDir = Join-Path $evDir 'B4-layout-out'
$rc = RunProbe @(('--test-layout=' + $okDir))
Check '正常模式 exit=0' ($rc -eq 0) "exit=$rc"
$rep = Join-Path $okDir 'layout-report.txt'
Check '报告文件已生成' (Test-Path -LiteralPath $rep) $rep
if (Test-Path -LiteralPath $rep) {
  $t = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8)

  # 汇总行必须自洽：fail=0 且结论 pass
  $sum = [regex]::Matches($t, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  Check '汇总行存在且 fail=0' ($null -ne $sum -and $sum.Groups[2].Value -eq '0') $sum.Value
  $checks = if ($sum) { [int]$sum.Groups[1].Value } else { 0 }
  Check '断言数 ≥ 25（防"表被截断"）' ($checks -ge 25) "checks=$checks"
  Check '结论为 pass' ($t -match '结论: pass') ''

  # 契约值必须**逐字出现**在报告里（不是"看起来对"）
  foreach ($needle in @('324x336', '424x436', '524x436', '224x136', '324x440', '428x336',
                        '405x420', '486x504', '648x672')) {
    Check ("契约值出现: " + $needle) ($t -match [regex]::Escape($needle)) ''
  }
  Check '翻转边界两侧都测到（352 不翻 / 351 翻）' (($t -match '空间恰好 352 → 不翻转') -and ($t -match '空间 351（少 1px）→ 翻转为向上')) ''
  Check '避让矩阵 30 用例、越界 0' ($t -match '用例=30 越界=0') ''
  Check '避让矩阵 30 用例、遮挡 0' ($t -match '用例=30 遮挡=0') ''
  Check '内建负向自证已报红' ($t -match '负向自证：错误期望值确实被判红\s+已报红') ''
  # ⚠ 不能断言"报告里没有任何 FAIL 行"：报告里**本来就有**一条 FAIL —— 那是探针内建负向自证的
  #   故意错误（`FAIL [自证] 3x3 面板宽 = 999`），它必须存在。正确断言 = 除自证行外零 FAIL。
  #   （首次运行实测踩到：把"夹具该有的红"当成产品缺陷，与"永远绿的夹具"是同一个错误的两面。）
  $realFail = @($t -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  Check '无 FAIL 行（自证行除外）' ($realFail.Count -eq 0) "非自证 FAIL=$($realFail.Count)"

  # 诚实性：单屏时必须留下"未测"，不得悄悄省略
  if ($t -match '显示器数量=1') {
    Check '单屏时明写"多屏边界未测"' ($t -match '本机仅 1 个显示器 → \*\*未测\*\*') ''
  }
  if ($t -match '扣减\(左/上/右/下\)=0/0/0/0') {
    Check '任务栏自动隐藏时如实记录（rcWork==rcMonitor）' ($t -match 'work=\(0,0\)-\(1920,1200\)') ''
  }
}

# ---------- ② 负向：故意破坏模式必须变红 ----------
$brkDir = Join-Path $evDir 'B4-layout-break-out'
$rc2 = RunProbe @(('--test-layout=' + $brkDir), '--test-layout-break')
Check '破坏模式 exit≠0（门禁真的会红）' ($rc2 -ne 0) "exit=$rc2"
$rep2 = Join-Path $brkDir 'layout-report.txt'
if (Test-Path -LiteralPath $rep2) {
  $t2 = [IO.File]::ReadAllText($rep2, [Text.Encoding]::UTF8)
  Check '破坏模式报告含 FAIL 行' ($t2 -match '(?m)^FAIL ') ''
  Check '破坏模式结论为 fail' ($t2 -match '结论: fail') ''
} else {
  $script:bad++
  Write-Output 'FAIL 破坏模式报告缺失（负向证明不成立）'
}

Write-Output ''
if ($script:bad -eq 0) { Write-Output 'B4 自检（切片 1）全部通过。'; exit 0 }
Write-Output ("B4 自检失败 {0} 项。" -f $script:bad)
exit 2
