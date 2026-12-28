#requires -Version 7.0
# bench.ps1 —— B4 产出的性能采样夹具（批次计划 B4 卡片：`tools/bench.ps1`）
# 用法：pwsh -NoProfile -File tools/bench.ps1 [-Seconds 5] [-Tag b4] [-ResourcesOnly] [-Slim]
# 退出码：0 = 采样完成；2 = 超预算或采样失败
#
# 采什么（B4 卡片 + A3/A4 的需要）：
#   · 帧时：读产品日志里 test-widget 的帧统计（A3 初测：≥95% 帧 ≤16.7ms、P99 ≤20ms）
#   · A4 正式采样用 -Slim -Seconds 300，收起和展开分别检查 CPU <0.5%、私有工作集 ≤40 MiB。
# 纪律：只读，不注入任何输入；产品进程自己起自己退。

param(
  [switch]$ResourcesOnly,
  [switch]$Slim,
  [ValidateRange(1, 86400)][int]$Seconds = 5,
  [ValidatePattern('^[A-Za-z0-9_-]+$')]
  [string]$Tag = 'b4'
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path $PSScriptRoot -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
if ($Slim) {
  $ResourcesOnly = $true
  $exe = Join-Path $root 'build-slim\bin\MacFolder.exe'
}
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$evPath = Join-Path $root ("docs\evidence\{0}-bench-{1}.log" -f $Tag, $stamp)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

Emit ("# 证据: {0}-bench" -f $Tag)
Emit "Seconds=$Seconds Tag=$Tag ResourcesOnly=$ResourcesOnly Slim=$Slim"
Emit ("环境: PowerShell {0} / {1}" -f $PSVersionTable.PSVersion, (Get-CimInstance Win32_OperatingSystem).Caption)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

if (-not (Test-Path -LiteralPath $exe)) {
  Emit "FAIL 找不到 exe: $exe"
  [IO.File]::WriteAllText($evPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
  exit 2
}

$failed = $false
if (-not $ResourcesOnly) {
# ---------- ① 帧时（A3）：跑一次 test-widget，从报告里读帧统计 ----------
Emit '## 帧时（A3 初测）'
$wDir = Join-Path $env:TEMP ("mf-a3-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $wDir | Out-Null
$o = Join-Path $env:TEMP ('mf-bench-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.txt')
$e2 = Join-Path $env:TEMP ('mf-bench-err-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.txt')
# 不用 -Wait：会连后代进程一起等（KI-073 教训：MSVC mspdbsrv 会让 -Wait 永久挂住）
$p = Start-Process -FilePath $exe -ArgumentList ('"--test-widget=' + $wDir + '"') -PassThru -WindowStyle Hidden `
      -RedirectStandardOutput $o -RedirectStandardError $e2
$dl = (Get-Date).AddSeconds(180)
while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 200 }
if (-not $p.HasExited) { try { $p.Kill($true) } catch {}; Emit 'FAIL test-widget 超时未退出' }
else { Emit ("test-widget exit={0}" -f $p.ExitCode) }
if (-not $p.HasExited -or $p.ExitCode -ne 0) { $failed = $true }

$wrep = Join-Path $wDir 'widget-report.txt'
if (Test-Path -LiteralPath $wrep) {
  $wt = [IO.File]::ReadAllText($wrep, [Text.Encoding]::UTF8)
  $sum = [regex]::Matches($wt, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  if (!$sum -or $sum.Groups[2].Value -ne '0') { $failed = $true }
  if ($sum) { Emit ("widget 自证: checks={0} fail={1}" -f $sum.Groups[1].Value, $sum.Groups[2].Value) }
  else { Emit 'FAIL widget 报告缺少汇总' }
  foreach ($m in [regex]::Matches($wt, '(?m)^(OK|FAIL)\s+(帧时统计已采集|超预算帧比例[^\r\n]*)')) {
    Emit ('  ' + $m.Value.Trim())
  }
} else {
  $failed = $true
  Emit 'FAIL 未生成 widget 报告（帧时无数据）'
}
Remove-Item $o, $e2 -Force -ErrorAction SilentlyContinue

}
# ---------- ② CPU / 工作集（A4 初测）：**3 文件夹 × 30 项**，分收起态/展开态 ----------
# B6 增补：A4 原文要求 3 文件夹 × 30 项，且 v5 起必须分两种工况写证据（R6-08/KI-038）。
#   为什么用 --config 指向临时夹具：不能拿用户真实配置做采样（数量与内容都不可控）。
Emit ''
Emit "## CPU / 工作集（A4，3 文件夹 × 30 项，采样 ${Seconds}s × 2 工况）"
if ($Seconds -lt 300) { Emit '短采样，仅用于诊断，不能作为 A4 验收结论。' }

$fixtureDir = Join-Path $env:TEMP ('mf-bench-fix-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixtureDir | Out-Null
$fixture = Join-Path $fixtureDir 'folders.json'

# 30 个**真实存在**的条目（图标解析走产品同一条路径；不用不存在的路径，否则测的是失败分支）
$sys = Join-Path $env:WINDIR 'System32'
$pool = @(Get-ChildItem -LiteralPath $sys -Filter *.exe -ErrorAction SilentlyContinue |
          Sort-Object Name | Select-Object -First 30 -ExpandProperty FullName)
if ($pool.Count -lt 30) {
  throw ("系统目录里只找到 {0} 个 exe，夹具条目数会不足 30" -f $pool.Count)
}
$folders = @()
for ($f = 0; $f -lt 3; $f++) {
  $items = @()
  for ($i = 0; $i -lt $pool.Count; $i++) {
    $items += [ordered]@{ path = $pool[$i]; order = $i; display = ""; icon = "" }
  }
  $folders += [ordered]@{
    id = ("g-0{0}" -f ($f + 1))
    name = ("采样文件夹 {0}" -f ($f + 1))
    label = ("采样 {0}" -f ($f + 1))
    lastMonitor = '\\.\DISPLAY1'
    positions = @{ '\\.\DISPLAY1' = @{ x = (200 + $f * 220); y = 260 } }
    appearance = @{ grid = '5x4'; expand = 'down' }
    source = @{ mode = 'owned'; path = '' }
    items = $items
  }
}
$cfgObj = [ordered]@{
  schema = 2
  settings = [ordered]@{
    theme = 'auto'; glassStrength = 0.5; expand = 'down'; grid = '5x4'
    collapseAfterLaunch = $false; hotkey = 'Ctrl+Alt+Space'; coexistWarn = $true
    portable = $false; onboardingDone = $false; autostart = $false
  }
  folders = $folders
}
[IO.File]::WriteAllText($fixture, ($cfgObj | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
Emit ("夹具: {0}（3 文件夹 × {1} 项）" -f $fixture, $pool.Count)

# A4：按 PID 读取 Windows 的私有驻留页计数，PrivateMemorySize64 是提交量，不能代替。
Add-Type -TypeDefinition @"
using System.Runtime.InteropServices;
public static class MacFolderBenchPipe {
  [DllImport("kernel32.dll",SetLastError=true)]
  public static extern bool GetNamedPipeServerProcessId(Microsoft.Win32.SafeHandles.SafePipeHandle pipe,out uint pid);
}
"@
function Close-BenchInstance($app) {
  if ($app.HasExited) { return }
  $pipe = [IO.Pipes.NamedPipeClientStream]::new('.', 'MacFolder.SingleInstance', 'InOut')
  try {
    $pipe.Connect(3000)
    [uint32]$server = 0
    if (-not [MacFolderBenchPipe]::GetNamedPipeServerProcessId($pipe.SafePipeHandle, [ref]$server) -or $server -ne $app.Id) {
      throw '管道与本次采样 PID 不一致，未发送退出指令'
    }
    $msg = [Text.Encoding]::Unicode.GetBytes('quit')
    $pipe.Write($msg,0,$msg.Length)
    $pipe.Flush()
  } finally { $pipe.Dispose() }
  if (-not $app.WaitForExit(8000)) { throw '采样实例未按时退出' }
}

function Measure-Condition([string]$mode) {
  if (Get-Process MacFolder -ErrorAction SilentlyContinue) { throw '已有 MacFolder 实例，未启动采样' }
  $output = Join-Path $fixtureDir "$mode.out"
  $config = Join-Path $fixtureDir "$mode.json"
  Copy-Item -LiteralPath $fixture -Destination $config
  $argv = @("--config=`"$config`"")
  if ($mode -eq 'expanded') { $argv += '--expand-all' }
  $watch = [Diagnostics.Stopwatch]::StartNew()
  $app = Start-Process $exe -ArgumentList $argv -PassThru -WindowStyle Hidden -RedirectStandardOutput $output
  try {
    do {
      Start-Sleep -Milliseconds 25
      if ($app.HasExited -or $watch.Elapsed.TotalSeconds -gt 30) { throw '采样实例启动失败' }
      $log = Get-Content -LiteralPath $output -Encoding Unicode -Raw
    } until ($log -match '进入消息循环')
    if ($log -notmatch '多文件夹 3 个' -or [regex]::Matches($log, '条目来自配置（30 项）').Count -ne 3 -or
        ($mode -eq 'expanded' -and $log -notmatch 'expand-all 生效')) {
      throw '未确认三窗口各 30 项的采样工况'
    }
    Emit "$mode PID=$($app.Id) startToLoopMs=$($watch.ElapsedMilliseconds) polling=25ms"
    Start-Sleep -Seconds 4
    $peak = 0L
    $totalPeak = 0L
    $app.Refresh()
    $startCPU = $app.TotalProcessorTime
    $watch.Restart()
    for ($i=1; $i -le $Seconds; $i++) {
      $delay = $i * 1000 - $watch.ElapsedMilliseconds
      if ($delay -gt 0) { Start-Sleep -Milliseconds $delay }
      for ($attempt=0; $attempt -le 2; $attempt++) {
        $row = $null
        if ($attempt) { Start-Sleep -Milliseconds 100 }
        if (!$app.HasExited) {
          $row = Get-CimInstance Win32_PerfRawData_PerfProc_Process -Filter "IDProcess=$($app.Id)" -Property WorkingSetPrivate,WorkingSet -ErrorAction SilentlyContinue
        }
        if ($app.HasExited) {
          $reason = "采样实例提前退出，样本 $i，ExitCode=$($app.ExitCode)"
          Emit $reason
          if (Test-Path -LiteralPath $output) {
            Get-Content -LiteralPath $output -Encoding Unicode -Tail 15 -ErrorAction SilentlyContinue | ForEach-Object { Emit $_ }
          }
          throw $reason
        }
        $privateBytes = if ($null -ne $row) { $row.WorkingSetPrivate }
        $totalBytes = if ($null -ne $row) { $row.WorkingSet }
        if ($privateBytes -gt 0 -and $totalBytes -gt 0) {
          if ($privateBytes -le $totalBytes) { break }
          $reason = '私有工作集超过总工作集'
        } else {
          $reason = '工作集计数缺失或无效'
        }
        if ($attempt -eq 2) {
          if ($null -eq $privateBytes) { $privateBytes = '<null>' }
          if ($null -eq $totalBytes) { $totalBytes = '<null>' }
          throw "$reason，样本 $i，WorkingSetPrivate=$privateBytes WorkingSet=$totalBytes"
        }
      }
      if ($row.WorkingSetPrivate -gt $peak) { $peak = $row.WorkingSetPrivate }
      if ($row.WorkingSet -gt $totalPeak) { $totalPeak = $row.WorkingSet }
      $lines.Add("$mode $i $($watch.ElapsedMilliseconds) $($row.WorkingSetPrivate) $($row.WorkingSet)")
      if ($i % 60 -eq 0) { Write-Output "$mode $i/$Seconds" }
    }
    $app.Refresh()
    $cpu = 100 * ($app.TotalProcessorTime - $startCPU).TotalSeconds / $watch.Elapsed.TotalSeconds
    $pass = $peak -le 40MB -and $cpu -lt 0.5
    if (!$pass) { $script:failed = $true }
    Emit ("{0} privatePeakMiB={1:F3} totalPeakMiB={2:F3} cpuPercent={3:F4} inBudget={4}" -f $mode,($peak/1MB),($totalPeak/1MB),$cpu,$pass)
  } finally { Close-BenchInstance $app }
}

try {
  Emit "SHA256=$((Get-FileHash $exe).Hash) CPU=one-core privateLimitBytes=41943040 warmup=4s"
  Emit 'mode sample elapsedMs WorkingSetPrivateBytes WorkingSetBytes'
  Measure-Condition collapsed
  Measure-Condition expanded
} catch {
  $failed = $true
  Emit "FAIL $_"
} finally {
  [IO.File]::WriteAllLines($evPath, $lines, [Text.UTF8Encoding]::new($false))
  Write-Output "证据: $evPath"
}
if ($failed) { exit 2 }
exit 0
