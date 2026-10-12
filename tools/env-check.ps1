#requires -Version 7.0
# 环境自检：确认本机工具链 / 编码 / 仓库前提仍然成立
# 用途：批次第 0 步（基线回归）与排障时各跑一次；结论写入 docs/evidence/ENV-check-<yyyyMMdd-HHmm>.log
# 用法：pwsh -NoProfile -File tools/env-check.ps1
# 退出码：0 = 全部通过；2 = 有失败项
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path $PSScriptRoot -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
# R6-01：支持 MF_EVIDENCE_DIR 覆盖证据目录 —— 门禁 0 夹具（prove-env-check-can-fail.ps1）
#   用它把证据导到临时夹具目录，避免两组对照在同一秒内互相覆盖、也不污染 docs/evidence。
$evDir = if ($env:MF_EVIDENCE_DIR) { $env:MF_EVIDENCE_DIR } else { (Join-Path $root 'docs\evidence') }
$logPath = Join-Path $evDir ("ENV-check-{0}.log" -f $stamp)

$lines = [System.Collections.Generic.List[string]]::new()
$script:fails = 0
$script:total = 0
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
# R6-01（P1）：Check 内部把 $ErrorActionPreference 设为 Stop，并对返回值做非空断言。
#   原因（2026-10-12 实测）：'Continue' 下【原生程序】（如 git.exe）写 stderr 不产生 ErrorRecord，
#   `& git --badflag` 返回 $null 而 catch 永不触发 → 照常打印 OK 并计入通过（"永绿检查"）。
#   本项目同族事故：KI-002（门禁打印 FAIL 却 exit 0）。
#   规则：门禁脚本改动后必须跑 tools/prove-gate-can-fail.ps1 同族负向证明（见 §R6 负向用例）。
function Check([string]$name, [scriptblock]$body, [switch]$AllowEmpty) {
  $script:total++
  $prev = $ErrorActionPreference
  try {
    $ErrorActionPreference = 'Stop'
    $d = & $body
    if ($null -eq $d) { $d = '' }
    $s = [string]$d
    # R6-01：原生命令失败时返回空字符串/空数组。空 = 没测到，不是"通过"。
    if (-not $AllowEmpty -and [string]::IsNullOrWhiteSpace($s)) {
      throw '返回值为空（命令未产生输出，按失败处理）'
    }
    Emit ("OK   {0,-24} {1}" -f $name, $s)
  } catch {
    $script:fails++
    Emit ("FAIL {0,-24} {1}" -f $name, $_.Exception.Message)
  } finally {
    $ErrorActionPreference = $prev
  }
}

$vsRoot   = 'C:\Program Files\Microsoft Visual Studio\18\Community'
$sdkInc   = 'C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0'
$edgeList = @(
  'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',
  'C:\Program Files\Microsoft\Edge\Application\msedge.exe'
)

Emit ("# 证据: ENV-check")
Emit ("命令: pwsh -NoProfile -File tools/env-check.ps1")
Emit ("环境: Windows zh-CN / PowerShell {0}" -f $PSVersionTable.PSVersion)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

Check 'PowerShell 7' {
  if ($PSVersionTable.PSVersion.Major -lt 7) { throw ("需要 7.x，实测 {0}" -f $PSVersionTable.PSVersion) }
  ("v{0} {1}" -f $PSVersionTable.PSVersion, $PSVersionTable.PSEdition)
}

Check '系统代码页' {
  $acp = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Nls\CodePage').ACP
  $note = ''
  if ($acp -eq 936) { $note = '（936：原生进程 stdout 不可走管道，见设计经验）' }
  ("ACP={0}{1}" -f $acp, $note)
}

Check 'Edge 无头渲染' {
  $e = $edgeList | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
  if (-not $e) { throw '未找到 msedge.exe' }
  ("v{0} @ {1}" -f (Get-Item -LiteralPath $e).VersionInfo.ProductVersion, $e)
}

Check 'MSVC cl.exe' {
  $base = Join-Path $vsRoot 'VC\Tools\MSVC'
  $ver  = Get-ChildItem -LiteralPath $base -Directory | Sort-Object Name -Descending | Select-Object -First 1
  if (-not $ver) { throw ("未找到 MSVC 工具集: {0}" -f $base) }
  $cl = Join-Path $ver.FullName 'bin\Hostx64\x64\cl.exe'
  if (-not (Test-Path -LiteralPath $cl)) { throw ("缺 cl.exe: {0}" -f $cl) }
  ("MSVC {0}" -f $ver.Name)
}

Check 'vcvars64.bat' {
  $p = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
  if (-not (Test-Path -LiteralPath $p)) { throw ("缺 {0}" -f $p) }
  '就位'
}

Check 'CMake' {
  $p = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
  if (-not (Test-Path -LiteralPath $p)) { throw ("缺 {0}" -f $p) }
  $v = (& $p --version | Select-Object -First 1)
  ("{0}" -f $v)
}

Check 'Ninja' {
  $p = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
  if (-not (Test-Path -LiteralPath $p)) { throw ("缺 {0}" -f $p) }
  '就位'
}

Check 'Windows SDK 头文件' {
  $need = @('um\d2d1_3.h', 'um\dwrite_3.h', 'um\wincodec.h', 'shared\dxgi1_2.h')
  $miss = @()
  foreach ($n in $need) { if (-not (Test-Path -LiteralPath (Join-Path $sdkInc $n))) { $miss += $n } }
  if ($miss.Count -gt 0) { throw ('缺: ' + ($miss -join ', ')) }
  '4/4 就位'
}

Check 'git' {
  $v  = & git --version
  if ([string]::IsNullOrWhiteSpace([string]$v)) { throw 'git --version 无输出（git 不可用或不在 PATH）' }
  $ac = & git config --get core.autocrlf
  $qp = & git config --get core.quotepath
  if ([string]::IsNullOrWhiteSpace([string]$ac)) { throw '读不到 core.autocrlf（git 配置不可读）' }
  if ([string]::IsNullOrWhiteSpace([string]$qp)) { throw '读不到 core.quotepath（git 配置不可读）' }
  ("{0} / autocrlf={1} / quotepath={2}" -f $v, $ac, $qp)
}

Check '仓库状态' {
  $head = & git rev-parse --short HEAD
  if ([string]::IsNullOrWhiteSpace([string]$head)) { throw 'git rev-parse 无输出（当前目录不是 git 仓库）' }
  $tags   = ((& git tag -l) -join ',')
  $dirty  = @(& git status --porcelain).Count
  ("HEAD={0} tags=[{1}] 未提交文件={2}" -f $head, $tags, $dirty)
}

Check '第三方文件哈希' {
  $exp = @{
    'liquid-glass.umd.min.js' = @(44274, '065C1FBDDB95FC31945F3D4A41D86D7590BC6470CB26BA19AD3B61A5D74DFBD8')
    'liquid-glass.css'        = @(16371, 'BBD4F4AF5E93AFA4FD97E39C1505BA74CBB4F3F3B78835EEFEB77CCFE5DCB4D5')
    'LICENSE'                 = @(1066,  '90D8062A09F1CE07229374ECE66000DD1A8ED318F77E0A54F2934FEA21A61A1A')
  }
  $bad = @()
  foreach ($k in $exp.Keys) {
    $p = Join-Path $root ("third_party\liquid-glass\{0}" -f $k)
    if (-not (Test-Path -LiteralPath $p)) { $bad += ("{0}(缺)" -f $k); continue }
    $size = (Get-Item -LiteralPath $p).Length
    $hash = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash
    if ($size -ne $exp[$k][0] -or $hash -ne $exp[$k][1]) {
      $bad += ("{0}(实际 {1}B {2}…)" -f $k, $size, $hash.Substring(0, 8))
    }
  }
  if ($bad.Count -gt 0) { throw ('与 PROVENANCE §2 不符: ' + ($bad -join '; ')) }
  '3/3 相符'
}

Emit '--- 原始输出结束 ---'
$summary = ("结论: {0}（共 {1} 项，失败 {2} 项）" -f ($(if ($script:fails -eq 0) { 'pass' } else { 'fail' })), $script:total, $script:fails)
Emit $summary

$dir = Split-Path $logPath -Parent
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }[IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $logPath)

if ($script:fails -gt 0) { exit 2 }
exit 0
