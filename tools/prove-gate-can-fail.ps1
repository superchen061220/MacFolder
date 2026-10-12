#requires -Version 7.0
# 门禁 0 · 夹具可被反证（批次计划 v2 · C.0）
# 做两件事，缺一不可：
#   控制组：未改动的样板副本 → 门禁必须 exit 0（证明"环境正常时会报绿"）
#   实验组：注入故意破坏的副本 → 门禁必须 exit ≠ 0（证明"真出问题时会报红"）
# 用法：pwsh -NoProfile -File tools/prove-gate-can-fail.ps1 [-Batch R0]
# 退出码：0 = PROOF PASS；2 = PROOF FAIL（门禁不可信，登记 known-issues）
param(
  [string]$Batch = 'R0',
  [ValidateSet('clicktest')]
  [string]$Break = 'clicktest'
)

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path $PSScriptRoot -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\{0}-gate-proof-{1}.log" -f $Batch, $stamp)

$psCmd = (Get-Command pwsh -ErrorAction SilentlyContinue)
$ps = if ($psCmd) { $psCmd.Source } else { Join-Path $PSHOME 'pwsh.exe' }

$srcGate = Join-Path $root 'design\selftest-v2.ps1'
$srcHtml = Join-Path $root 'design\MacFolder-UI样板-v2.html'
$srcLib  = Join-Path $root 'third_party\liquid-glass'

$tmp = Join-Path $env:TEMP ('mf-gate-proof-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

Emit ("# 证据: {0}-gate-proof" -f $Batch)
Emit ("命令: pwsh -NoProfile -File tools/prove-gate-can-fail.ps1 -Batch {0} -Break {1}" -f $Batch, $Break)
Emit ("环境: PowerShell {0} / 夹具目录 {1}" -f $PSVersionTable.PSVersion, $tmp)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

if (-not (Test-Path -LiteralPath $srcGate)) { Emit ("FAIL 找不到门禁脚本: {0}" -f $srcGate); Emit '结论: fail（缺少被测门禁）'; [IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false)); exit 2 }
if (-not (Test-Path -LiteralPath $srcHtml)) { Emit ("FAIL 找不到样板: {0}" -f $srcHtml); Emit '结论: fail（缺少被测样板）'; exit 2 }
if (-not (Test-Path -LiteralPath $srcLib))  { Emit ("FAIL 找不到第三方库: {0}" -f $srcLib); Emit '结论: fail（缺少第三方库）'; exit 2 }

# ---- 建两份夹具：control（原样）/ broken（注入破坏）----
function New-Fixture {
  param([string]$Name)
  $d = Join-Path $tmp $Name
  New-Item -ItemType Directory -Path (Join-Path $d 'design') -Force | Out-Null
  New-Item -ItemType Directory -Path (Join-Path $d 'third_party') -Force | Out-Null
  Copy-Item -LiteralPath $srcGate -Destination (Join-Path $d 'design\selftest-v2.ps1')
  Copy-Item -LiteralPath $srcHtml -Destination (Join-Path $d 'design\MacFolder-UI样板-v2.html')
  Copy-Item -LiteralPath $srcLib  -Destination (Join-Path $d 'third_party\liquid-glass') -Recurse
  return $d
}

$ctrlDir = New-Fixture -Name 'control'
$brkDir  = New-Fixture -Name 'broken'

# ---- 注入破坏：让 ?clicktest=1 的用例抛异常（精确复现 P0-2 的触发形状）----
$brkHtml = Join-Path $brkDir 'design\MacFolder-UI样板-v2.html'
$txt = [IO.File]::ReadAllText($brkHtml)
$needle = 'window.__MF.clickTest = runClickSelfTest();'
$hits = ([regex]::Matches($txt, [regex]::Escape($needle))).Count
if ($hits -ne 1) { Emit ("FAIL 注入点未唯一命中（命中 {0} 次）: {1}" -f $hits, $needle); Emit '结论: fail（夹具无法建立）'; exit 2 }
$txt = $txt.Replace($needle, "throw new Error('deliberate-break');")
[IO.File]::WriteAllText($brkHtml, $txt, [Text.UTF8Encoding]::new($false))
Emit ("注入: -Break {0} → 已把 [{1}] 替换为 throw（命中 1 次）" -f $Break, $needle)

# ---- 跑门禁 ----
function Invoke-Gate {
  param([string]$FixtureRoot, [string]$Tag)
  $gate = Join-Path $FixtureRoot 'design\selftest-v2.ps1'
  $o = Join-Path $tmp ($Tag + '.out.txt')
  $e = Join-Path $tmp ($Tag + '.err.txt')
  # SEC-04（P2）：-File 的脚本路径显式加引号 —— -ArgumentList 以空格拼接，含空格路径会被拆参。
  #   2026-10-12 实测：含空格路径下子进程 exit=64（项目根当前无空格，属潜在缺陷）。
  $p = Start-Process -FilePath $ps -ArgumentList @('-NoProfile', '-File', ('"' + $gate + '"')) -Wait -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  return @{ code = $p.ExitCode; out = $o; err = $e }
}

$ctrl = Invoke-Gate -FixtureRoot $ctrlDir -Tag 'control'
$brk  = Invoke-Gate -FixtureRoot $brkDir  -Tag 'broken'

function Tail-Of {
  param([string]$File, [int]$N = 8)
  if (Test-Path -LiteralPath $File) { return @(Get-Content -LiteralPath $File -Tail $N) }
  return @()
}

$ctrlOut = Tail-Of -File $ctrl.out
$brkOut  = Tail-Of -File $brk.out

Emit ''
Emit ("[控制组] exit={0}" -f $ctrl.code)
$ctrlOut | ForEach-Object { Emit ('    | ' + $_) }
Emit ''
Emit ("[实验组] exit={0}" -f $brk.code)
$brkOut | ForEach-Object { Emit ('    | ' + $_) }
Emit ''

$ctrlGreen  = ($ctrl.code -eq 0) -and (($ctrlOut -join "`n") -match '自检全部通过')
$brkCaught  = ($brk.code -ne 0)

Emit ("控制组报绿（exit 0 且含 [自检全部通过]）: {0}" -f $ctrlGreen)
Emit ("实验组报红（exit ≠ 0）:                     {0}" -f $brkCaught)
Emit '--- 原始输出结束 ---'
$proofPass = ($ctrlGreen -and $brkCaught)
if ($proofPass) {
  Emit '结论: pass（PROOF PASS · 门禁既能在正常时报绿、也能在破坏时报红）'
} else {
  Emit '结论: fail（PROOF FAIL · 门禁不可信，登记 known-issues）'
  if (-not $brkCaught) { Emit '  → 实验组未报红：对应已知问题 KI-002（门禁可打印 FAIL 却 exit 0）' }
  if (-not $ctrlGreen) { Emit '  → 控制组未报绿：先修环境/样板基线，再看门禁结论' }
}

$dir = Split-Path $logPath -Parent
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $logPath)

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($proofPass) { exit 0 }
exit 2
