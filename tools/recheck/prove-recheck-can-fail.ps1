#requires -Version 7.0
# 门禁 0 · 复检套件（tools/recheck/b2-recheck.ps1）可被反证
# 用法：pwsh -NoProfile -File tools/recheck/prove-recheck-can-fail.ps1
# 退出码：0 = PROOF PASS（控制组报绿 + 实验组报红）；2 = 证明失败；3 = 夹具自身异常
#
# 为什么需要它（批次计划 v5 · C.0）：
#   "一个永远绿的夹具与一个永远红的夹具同样危险"。b2-recheck.ps1 是本项目新增的门禁脚本，
#   必须先证明它**在正常时报绿、在被破坏时报红**，它的结论才可信。
# 本脚本用 -Only env 把两组都压到最短路径（只跑 env-check 一步），控制组/实验组各 ~10s。

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$src  = Join-Path $PSScriptRoot 'b2-recheck.ps1'
$psCmd = Get-Command pwsh -ErrorAction SilentlyContinue
$ps = if ($psCmd) { $psCmd.Source } else { Join-Path $PSHOME 'pwsh.exe' }

if (-not (Test-Path -LiteralPath $src)) { Write-Output "FAIL 找不到被测脚本: $src"; exit 3 }

$tmp = Join-Path $env:TEMP ('mf-recheck-proof-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $tmp -Force | Out-Null

$ctrl = Join-Path $tmp 'b2-recheck-control.ps1'
$exp  = Join-Path $tmp 'b2-recheck-broken.ps1'
Copy-Item -LiteralPath $src -Destination $ctrl -Force

# 注入：把 env-check 那一条断言的条件改成恒假（模拟"门禁该红时是否真红"）
$needle = "Assert 'env-check exit=0' (`$rc -eq 0) ""exit=`$rc"""
$text = [IO.File]::ReadAllText($src, [Text.UTF8Encoding]::new($false))
$hits = ([regex]::Matches($text, [regex]::Escape($needle))).Count
if ($hits -ne 1) {
  Write-Output "FAIL 注入锚点命中 $hits 次（期望 1 次）——锚点已失效，请同步更新本证明脚本"
  Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
  exit 3
}
$broken = $text.Replace($needle, "Assert 'env-check exit=0' (`$false) ""SABOTAGE-INJECTED""")
[IO.File]::WriteAllText($exp, $broken, [Text.UTF8Encoding]::new($false))
Write-Output "注入: 把 env-check 断言条件改为 `$false（命中 1 次）"

function RunOne([string]$label, [string]$path) {
  $o = Join-Path $tmp ($label + '.out.txt'); $e = Join-Path $tmp ($label + '.err.txt')
  $p = Start-Process -FilePath $ps -ArgumentList @(
        '-NoProfile', '-File', ('"' + $path + '"'),
        '-Root', ('"' + $root + '"'), '-Only', 'env', '-Label', $label
      ) -Wait -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $out = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Exit = $p.ExitCode; Out = $out }
}

Write-Output ''
Write-Output '[控制组] 未改动副本 → 必须 exit 0 且含 PASS 结论'
$c = RunOne 'recheckproof-control' $ctrl
Write-Output ("    控制组 exit={0}" -f $c.Exit)
foreach ($ln in ($c.Out -split "`r?`n" | Where-Object { $_ -match '^(OK|FAIL|结论)' })) { Write-Output ('    | ' + $ln) }

Write-Output ''
Write-Output '[实验组] 注入破坏副本 → 必须 exit ≠ 0 且含 FAIL 行'
$x = RunOne 'recheckproof-exp' $exp
Write-Output ("    实验组 exit={0}" -f $x.Exit)
foreach ($ln in ($x.Out -split "`r?`n" | Where-Object { $_ -match '^(OK|FAIL|结论)' })) { Write-Output ('    | ' + $ln) }

$ctrlGreen = ($c.Exit -eq 0) -and ($c.Out -match '结论: pass')
$expRed    = ($x.Exit -ne 0) -and ($x.Out -match '(?m)^FAIL ')

Write-Output ''
Write-Output ("控制组报绿（exit 0 且结论 pass）: {0}" -f $ctrlGreen)
Write-Output ("实验组报红（exit ≠ 0 且含 FAIL）: {0}" -f $expRed)
Write-Output ''
if ($ctrlGreen -and $expRed) {
  Write-Output '结论: pass（PROOF PASS · 复检套件既能在正常时报绿、也能在破坏时报红）'
  Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
  exit 0
}
Write-Output '结论: fail（PROOF FAIL · 复检套件不可信）'
Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
exit 2
