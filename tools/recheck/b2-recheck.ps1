#requires -Version 7.0
# B2′ 独立复检套件（对过往工作复检 —— 批次计划 v5 · C.1 五条门禁）
# 用法：pwsh -NoProfile -File tools/recheck/b2-recheck.ps1 [-Label suite] [-Only env,proofs,regression,build,selftests]
# 退出码：0 = 全过；2 = 有失败项
#
# 设计要点（全部来自本项目已实测的教训，不要再改回去）：
#  ① 一切子进程都用 Start-Process + RedirectStandardOutput/-Error（原始字节落盘）
#     —— 本机 ACP=936，原生 stdout 走 PowerShell 管道会被按 GBK 解码成乱码（2026-10-11 实测）。
#  ② -File 的脚本路径显式加引号（SEC-04）：Start-Process 不做引号转义，含空格路径会被拆参。
#  ③ 每一步都记退出码并断言期望值（不能只看"有没有输出"）——门禁 0 的精神。
#  ④ 辅助函数内所有 Emit 一律 `| Out-Null`：否则 `$rc = RunStep ...` 会拿到数组而不是退出码。
#  ⑤ 证据自己落盘到 docs/evidence/（D.1 命名），stdout 同时可见。

param(
  [switch]$SkipBuild,
  [switch]$SkipLaunch,
  [string]$Label = 'suite',
  [string]$Root = '',
  [string[]]$Only = @('env', 'proofs', 'regression', 'build', 'selftests')
)

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

# -Root 显式给出时优先（负向证明会把本脚本复制到别处跑，届时 $PSScriptRoot 不再是仓库内路径）
$root = if ($Root) { $Root } else { Split-Path (Split-Path $PSScriptRoot -Parent) -Parent }

$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$tmp   = Join-Path $env:TEMP ('mf-recheck-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $tmp -Force | Out-Null
$evPath = Join-Path $root ("docs\evidence\B2RECHECK-{0}-{1}.log" -f $Label, $stamp)

$psCmd = Get-Command pwsh -ErrorAction SilentlyContinue
$ps = if ($psCmd) { $psCmd.Source } else { Join-Path $PSHOME 'pwsh.exe' }

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

$script:bad = 0
$results = [System.Collections.Generic.List[string]]::new()

function RunStep {
  param([string]$name, [string]$file, [string[]]$argv, [string]$workdir = $root, [int]$timeoutSec = 600)
  $o = Join-Path $tmp ($name + '.out.txt')
  $e = Join-Path $tmp ($name + '.err.txt')
  # ⚠ 绝不用 `-Wait`（2026-10-13 实测踩坑）：`Start-Process -Wait` 会连**后代进程**一起等。
  #   构建步骤会留下 MSVC 的 `mspdbsrv.exe`（PDB server，长期驻留），于是：
  #   rebuild-clean.out.txt 早已写完 `[OK] build succeeded`，本套件却永久挂在这里
  #   （进程无任何子进程、无输出、job 卡死 6 分钟以上）。改为「只等直接子进程 + 硬超时」。
  $p = Start-Process -FilePath $file -ArgumentList $argv -WorkingDirectory $workdir -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $deadline = (Get-Date).AddSeconds($timeoutSec)
  while (-not $p.HasExited -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 200 }
  if (-not $p.HasExited) {
    try { $p.Kill($true) } catch { }
    Emit '' | Out-Null
    Emit ("### step: {0}   TIMEOUT（超过 {1}s，已强杀）" -f $name, $timeoutSec) | Out-Null
    return 124
  }
  $code = $p.ExitCode
  # ⚠ 本函数**必须只把退出码交出去**：Emit 走管道，若在函数内直接调用，
  #   调用方 `$rc = RunStep ...` 收到的是「日志行 + 退出码」数组，`$rc -eq 0` 恒为假
  #   —— 夹具瞬间变成永远红（或永远绿）的假门禁。KI-053 同族，故一律 `| Out-Null`。
  Emit '' | Out-Null
  Emit ("### step: {0}   exit={1}" -f $name, $code) | Out-Null
  foreach ($f in @($o, $e)) {
    if (Test-Path -LiteralPath $f) {
      $tag = if ($f -eq $e) { '[stderr] ' } else { '    | ' }
      foreach ($ln in ((ReadTextSmart $f) -split "`r?`n")) { Emit ($tag + $ln) | Out-Null }
    }
  }
  return $code
}

function Assert {
  param([string]$name, [bool]$cond, [string]$detail = '')
  if ($cond) { Emit ("OK   {0,-46} {1}" -f $name, $detail) }
  else { $script:bad++; Emit ("FAIL {0,-46} {1}" -f $name, $detail) }
  $results.Add(("{0}`t{1}`t{2}" -f $(if ($cond) { 'OK' } else { 'FAIL' }), $name, $detail))
}

function Want([string]$g) { return ($Only -contains $g) }

# 读子进程输出：**先认编码，不要猜**（本项目 2026-10-07 编码协议的实测结论）。
#   pwsh 子进程（脚本头部设了 [Console]::OutputEncoding=UTF8）→ UTF-8；
#   cmd.exe / vcvars 等原生命令在 ACP=936 下 → **GBK**，按 UTF-8 读会得到乱码
#   （实测 2026-10-13：build-b1.cmd 的 cmd 报错在证据里是 `'+' �����ڲ�…`）。
function ReadTextSmart([string]$f) {
  $bytes = [IO.File]::ReadAllBytes($f)
  $strict = [Text.UTF8Encoding]::new($false, $true)   # 非法字节即抛 → 落到 GBK
  try { return $strict.GetString($bytes) } catch { return [Text.Encoding]::GetEncoding(936).GetString($bytes) }
}

Emit ("# 证据: B2RECHECK-{0}" -f $Label)
Emit ("命令: pwsh -NoProfile -File tools/recheck/b2-recheck.ps1 -Label {0} -Only {1}" -f $Label, ($Only -join ','))
Emit ("环境: PowerShell {0} / 临时目录 {1} / Root {2}" -f $PSVersionTable.PSVersion, $tmp, $root)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '目标: 独立复检 B2′（外壳服务三件套）—— 不采信上一批自述，重新实测'
Emit '范围: env-check · 门禁0 负向证明 ×2 · 基线回归 · 全量重建 · B1 自检 · B2 自检'
Emit '--- 原始输出开始 ---'

# ---------- ① 环境自检 ----------
if (Want 'env') {
  $rc = RunStep 'env-check' $ps @('-NoProfile', '-File', ('"' + (Join-Path $root 'tools\env-check.ps1') + '"'))
  Assert 'env-check exit=0' ($rc -eq 0) "exit=$rc"
}

# ---------- ② 门禁 0：env-check 夹具可被反证 ----------
if (Want 'proofs') {
  $rc = RunStep 'prove-env-check-can-fail' $ps @('-NoProfile', '-File', ('"' + (Join-Path $root 'tools\prove-env-check-can-fail.ps1') + '"'))
  Assert 'prove-env-check-can-fail exit=0' ($rc -eq 0) "exit=$rc"
  $peOut = Join-Path $tmp 'prove-env-check-can-fail.out.txt'
  $peHit = $false
  if (Test-Path -LiteralPath $peOut) {
    $t = [IO.File]::ReadAllText($peOut, [Text.Encoding]::UTF8)
    $peHit = ($t -match 'PROOF PASS')
  }
  Assert 'env 门禁负向证明含 PROOF PASS' $peHit "匹配=$peHit"

  # ---------- ③ 门禁 0：样板门禁夹具可被反证 ----------
  $rc = RunStep 'prove-gate-can-fail' $ps @('-NoProfile', '-File', ('"' + (Join-Path $root 'tools\prove-gate-can-fail.ps1') + '"'), '-Batch', 'B2RECHECK')
  Assert 'prove-gate-can-fail exit=0' ($rc -eq 0) "exit=$rc"
  $pgOut = Join-Path $tmp 'prove-gate-can-fail.out.txt'
  $pgHit = $false
  if (Test-Path -LiteralPath $pgOut) {
    $t = [IO.File]::ReadAllText($pgOut, [Text.Encoding]::UTF8)
    $pgHit = ($t -match 'PROOF PASS')
  }
  Assert '样板门禁负向证明含 PROOF PASS' $pgHit "匹配=$pgHit"
}

# ---------- ④ 基线回归 ----------
if (Want 'regression') {
  $rc = RunStep 'regression' $ps @('-NoProfile', '-File', ('"' + (Join-Path $root 'tools\regression.ps1') + '"'), '-Batch', 'B2RECHECK')
  Assert 'regression exit=0' ($rc -eq 0) "exit=$rc"
}

# ---------- ⑤ 全量重建（删 build → configure → build） ----------
if ((Want 'build') -and (-not $SkipBuild)) {
  $buildDir = Join-Path $root 'build'
  if (Test-Path -LiteralPath $buildDir) { Remove-Item -LiteralPath $buildDir -Recurse -Force }
  $rc = RunStep 'rebuild-clean' 'cmd.exe' @('/c', 'tools\build-b1.cmd Release')
  Assert 'clean rebuild exit=0' ($rc -eq 0) "exit=$rc"
  $bo = Join-Path $tmp 'rebuild-clean.out.txt'
  if (Test-Path -LiteralPath $bo) {
    $bt = ReadTextSmart $bo
    $errs = @([regex]::Matches($bt, '(?im)^.*\berror\b.*$'))
    $warns = @([regex]::Matches($bt, '(?im)^.*\bwarning\b.*$'))
    Assert 'rebuild: 0 error' ($errs.Count -eq 0) "error 行=$($errs.Count)"
    Assert 'rebuild: 0 warning（/W4）' ($warns.Count -eq 0) "warning 行=$($warns.Count)"
    foreach ($m in ($warns | Select-Object -First 10)) { Emit ('    [warning] ' + $m.Value.Trim()) }
  }
  # 构建脚本自身的 stderr 必须为空：cmd 在 CP936 下误解析非 ASCII 注释会往 stderr 写假错误
  # （KI-072），会把"0 error"这个结论搅浑。
  $be = Join-Path $tmp 'rebuild-clean.err.txt'
  $beText = if (Test-Path -LiteralPath $be) { (ReadTextSmart $be).Trim() } else { '' }
  Assert '构建脚本 stderr 为空' ($beText.Length -eq 0) ("长度=" + $beText.Length)
  if ($beText.Length -gt 0) { foreach ($ln in ($beText -split "`r?`n")) { Emit ('    [build-stderr] ' + $ln) } }
  $exe = Join-Path $root 'build\bin\MacFolder.exe'
  $exeOk = Test-Path -LiteralPath $exe
  Assert 'exe 产出存在' $exeOk $exe
  if ($exeOk) {
    $h = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    $sz = (Get-Item -LiteralPath $exe).Length
    Emit ("    exe sha256={0} size={1}" -f $h, $sz)
  }
}

# ---------- ⑥/⑦ 端到端自检 ----------
if ((Want 'selftests') -and (-not $SkipLaunch)) {
  $rc = RunStep 'b1-selftest' $ps @('-NoProfile', '-File', ('"' + (Join-Path $root 'tools\b1-selftest.ps1') + '"'))
  Assert 'b1-selftest exit=0' ($rc -eq 0) "exit=$rc"
  $b1o = Join-Path $tmp 'b1-selftest.out.txt'
  $declared = $false; $hasFail = $true
  if (Test-Path -LiteralPath $b1o) {
    $t = [IO.File]::ReadAllText($b1o, [Text.Encoding]::UTF8)
    $declared = ($t -match 'B1 自检全部通过')
    $hasFail = [bool]($t -match '(?m)^FAIL')
  }
  Assert 'b1-selftest 声明全部通过' $declared ''
  Assert 'b1-selftest 无 FAIL 行' (-not $hasFail) "有FAIL行=$hasFail"

  $rc = RunStep 'b2-selftest' $ps @('-NoProfile', '-File', ('"' + (Join-Path $root 'tools\b2-selftest.ps1') + '"'))
  Assert 'b2-selftest exit=0' ($rc -eq 0) "exit=$rc"
  $b2o = Join-Path $tmp 'b2-selftest.out.txt'
  if (Test-Path -LiteralPath $b2o) {
    $t = [IO.File]::ReadAllText($b2o, [Text.Encoding]::UTF8)
    $okN = @([regex]::Matches($t, '(?m)^OK ')).Count
    $failN = @([regex]::Matches($t, '(?m)^FAIL ')).Count
    Assert 'b2-selftest 无 FAIL 行' ($failN -eq 0) "FAIL=$failN"
    Emit ("    b2-selftest OK 断言数 = {0}" -f $okN)
  }
}

Emit ''
Emit '--- 原始输出结束 ---'
Emit ("结论: {0}（失败 {1} 项）" -f ($(if ($script:bad -eq 0) { 'pass' } else { 'fail' })), $script:bad)
Emit '允许差异区域: 图标 PNG 字节可因源文件变化而不同；进程号/耗时/时间戳类数值允许不同（本套件只判退出码与文本断言）'
Emit '已知限制: 见 docs/known-issues.md §13（B2′）与复检追加条目'
Emit ''
Emit '--- 断言汇总 ---'
foreach ($r in $results) { Emit $r }

$dir = Split-Path -Parent $evPath
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($evPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $evPath)

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($script:bad -gt 0) { exit 2 }
exit 0
