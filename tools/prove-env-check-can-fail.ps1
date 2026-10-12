#requires -Version 7.0
# 门禁 0 · 夹具可被反证 —— env-check 专项（R6-01 修复的配套证明）
#
# 背景（2026-10-12 R6 审查）：tools/env-check.ps1 的「git」「仓库状态」两项曾是**永绿检查** ——
#   $ErrorActionPreference='Continue' 下原生程序（git.exe）写 stderr 不产生 ErrorRecord，
#   `& git --badflag` 返回 $null 而 catch 永不触发 → 照常打印 OK 并计入通过。
#   R6-01 修复：Check 内部改 Stop + 返回值非空断言。
#
# 本脚本做两组对照，缺一不可：
#   控制组：PATH 含 git → env-check 必须 exit 0（环境正常时报绿）
#   实验组：PATH 移除 git 目录 → env-check 必须 exit ≠ 0（git 不可用时报红）
# 两组都符合才算 PROOF PASS。
#
# 用法：pwsh -NoProfile -File tools/prove-env-check-can-fail.ps1 [-Batch R6]
# 退出码：0 = PROOF PASS；2 = PROOF FAIL（门禁不可信，登记 known-issues）

param([string]$Batch = 'R6')

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path $PSScriptRoot -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\{0}-env-gate-proof-{1}.log" -f $Batch, $stamp)

$psCmd = (Get-Command pwsh -ErrorAction SilentlyContinue)
$ps = if ($psCmd) { $psCmd.Source } else { Join-Path $PSHOME 'pwsh.exe' }
$srcGate = Join-Path $PSScriptRoot 'env-check.ps1'

$tmp = Join-Path $env:TEMP ('mf-env-proof-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $tmp -Force | Out-Null

# 让 env-check 把证据写到夹具目录，避免①污染 docs/evidence（本脚本自己就是证据）；
# ②两组在同一秒内跑、时间戳相同 → 互相覆盖（2026-10-12 首跑即踩到）。
# ⚠ 必须放在 $tmp 定义之后（首版放在前面，$env:MF_EVIDENCE_DIR 拿到 $null，覆盖未生效）。
$env:MF_EVIDENCE_DIR = $tmp

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

Emit ("# 证据: {0}-env-gate-proof" -f $Batch)
Emit ("命令: pwsh -NoProfile -File tools/prove-env-check-can-fail.ps1 -Batch {0}" -f $Batch)
Emit ("环境: PowerShell {0} / 夹具目录 {1}" -f $PSVersionTable.PSVersion, $tmp)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

if (-not (Test-Path -LiteralPath $srcGate)) {
  Emit ("FAIL 找不到 env-check: {0}" -f $srcGate)
  Emit '结论: fail（缺少被测门禁）'
  [IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
  exit 2
}

# ---- 定位 git 目录（用于"移除 PATH 中的 git"注入）----
$gitCmd = Get-Command git -ErrorAction SilentlyContinue
if (-not $gitCmd) {
  Emit 'FAIL 本机 PATH 中找不到 git，无法构造对照组（控制组也无从验证）'
  Emit '结论: fail（夹具无法建立：连 git 都不可用）'
  exit 2
}
$gitDir = Split-Path $gitCmd.Source -Parent
Emit ("git 目录: {0}" -f $gitDir)

# ---- 跑一次 env-check；$NoGit=$true 时把 git 目录从 PATH 摘掉 ----
function Invoke-EnvCheck {
  param([string]$Tag, [bool]$NoGit)
  $o = Join-Path $tmp ($Tag + '.out.txt')
  $e = Join-Path $tmp ($Tag + '.err.txt')
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $ps
  # SEC-04：-File 的脚本路径显式加引号（-ArgumentList 以空格拼接，含空格路径会被拆参）
  $psi.Arguments = '-NoProfile -File "' + $srcGate + '"'
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  if ($NoGit) {
    # 只摘 git 的 cmd 目录；pwsh 仍在 PATH（下面显式给绝对路径，不依赖 PATH）
    $clean = ($env:PATH -split ';' | Where-Object { $_ -ne $gitDir }) -join ';'
    $psi.EnvironmentVariables['PATH'] = $clean
  }
  $p = [System.Diagnostics.Process]::Start($psi)
  $stdout = $p.StandardOutput.ReadToEnd()
  $stderr = $p.StandardError.ReadToEnd()
  $p.WaitForExit()
  [IO.File]::WriteAllText($o, $stdout, [Text.UTF8Encoding]::new($false))
  if ($stderr) { [IO.File]::WriteAllText($e, $stderr, [Text.UTF8Encoding]::new($false)) }
  return @{ code = $p.ExitCode; out = $o }
}

# ---- 控制组 ----
$ctrl = Invoke-EnvCheck -Tag 'control' -NoGit $false
Emit ''
Emit ("[控制组] PATH 含 git → exit={0}" -f $ctrl.code)
Get-Content -LiteralPath $ctrl.out -Tail 4 | ForEach-Object { Emit ('    | ' + $_) }

# ---- 实验组：移除 PATH 中的 git ----
$brk = Invoke-EnvCheck -Tag 'broken' -NoGit $true
Emit ''
Emit ("[实验组] PATH 移除 git → exit={0}" -f $brk.code)
Get-Content -LiteralPath $brk.out -Tail 6 | ForEach-Object { Emit ('    | ' + $_) }

$ctrlGreen = ($ctrl.code -eq 0) -and ((Get-Content -LiteralPath $ctrl.out -Raw) -match '结论: pass')
$brkCaught = ($brk.code -ne 0) -and ((Get-Content -LiteralPath $brk.out -Raw) -match 'FAIL git')

Emit ''
Emit ("控制组报绿（exit 0 且结论 pass）:            {0}" -f $ctrlGreen)
Emit ("实验组报红（exit ≠ 0 且 FAIL git）:           {0}" -f $brkCaught)
Emit '--- 原始输出结束 ---'

$proofPass = ($ctrlGreen -and $brkCaught)
if ($proofPass) {
  Emit '结论: pass（PROOF PASS · env-check 既能在 git 正常时报绿、也能在 git 不可用时报红）'
} else {
  Emit '结论: fail（PROOF FAIL · env-check 不可信，登记 known-issues）'
  if (-not $brkCaught) { Emit '  → 实验组未报红：对应已修复的 R6-01（永绿检查）复发' }
  if (-not $ctrlGreen) { Emit '  → 控制组未报绿：先修环境/门禁基线，再看结论' }
}

$dir = Split-Path $logPath -Parent
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $logPath)

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($proofPass) { exit 0 }
exit 2
