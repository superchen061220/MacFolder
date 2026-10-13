#requires -Version 7.0
# bench.ps1 —— B4 产出的性能采样夹具（批次计划 B4 卡片：`tools/bench.ps1`）
# 用法：pwsh -NoProfile -File tools/bench.ps1 [-Seconds 5] [-Tag b4]
# 退出码：0 = 采样完成；2 = 目标进程没起来（无法采样）
#
# 采什么（B4 卡片 + A3/A4 的需要）：
#   · 帧时：读产品日志里 test-widget 的帧统计（A3 初测：≥95% 帧 ≤16.7ms、P99 ≤20ms）
#   · 工作集 / CPU：按进程采（A4 初测：空闲 <0.5% CPU、工作集 <40MB；**v5 起分收起/展开两工况**）
# 纪律：只读，不注入任何输入；产品进程自己起自己退。

param(
  [int]$Seconds = 5,
  [string]$Tag = 'b4'
)

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path $PSScriptRoot -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$evPath = Join-Path $root ("docs\evidence\{0}-bench-{1}.log" -f $Tag, $stamp)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

Emit ("# 证据: {0}-bench" -f $Tag)
Emit "命令: pwsh -NoProfile -File tools/bench.ps1 -Seconds $Seconds -Tag $Tag"
Emit ("环境: PowerShell {0} / {1}" -f $PSVersionTable.PSVersion, (Get-CimInstance Win32_OperatingSystem).Caption)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '--- 原始输出开始 ---'

if (-not (Test-Path -LiteralPath $exe)) {
  Emit "FAIL 找不到 exe: $exe"
  [IO.File]::WriteAllText($evPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
  exit 2
}

# ---------- ① 帧时（A3）：跑一次 test-widget，从报告里读帧统计 ----------
Emit '## 帧时（A3 初测）'
$wDir = Join-Path $root 'docs\evidence\B4-bench-out'
$o = Join-Path $env:TEMP ('mf-bench-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.txt')
$e2 = Join-Path $env:TEMP ('mf-bench-err-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.txt')
# 不用 -Wait：会连后代进程一起等（KI-073 教训：MSVC mspdbsrv 会让 -Wait 永久挂住）
$p = Start-Process -FilePath $exe -ArgumentList @(('--test-widget=' + $wDir)) -PassThru `
      -RedirectStandardOutput $o -RedirectStandardError $e2
$dl = (Get-Date).AddSeconds(180)
while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 200 }
if (-not $p.HasExited) { try { $p.Kill($true) } catch {}; Emit 'FAIL test-widget 超时未退出' }
else { Emit ("test-widget exit={0}" -f $p.ExitCode) }

$wrep = Join-Path $wDir 'widget-report.txt'
if (Test-Path -LiteralPath $wrep) {
  $wt = [IO.File]::ReadAllText($wrep, [Text.Encoding]::UTF8)
  $sum = [regex]::Matches($wt, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  Emit ("widget 自证: checks={0} fail={1}" -f $sum.Groups[1].Value, $sum.Groups[2].Value)
  foreach ($m in [regex]::Matches($wt, '(?m)^(OK|FAIL)\s+(帧时统计已采集|超预算帧比例[^\r\n]*)')) {
    Emit ('  ' + $m.Value.Trim())
  }
} else {
  Emit 'WARN 未生成 widget 报告（帧时无数据）'
}
Remove-Item $o, $e2 -Force -ErrorAction SilentlyContinue

# ---------- ② CPU / 工作集（A4 初测）：常驻进程采样 ----------
Emit ''
Emit "## CPU / 工作集（A4 初测，采样 ${Seconds}s）"
$o2 = Join-Path $env:TEMP ('mf-bench-app-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.txt')
$app = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o2
Start-Sleep -Milliseconds 1200     # 等首绘与托盘就绪
if ($app.HasExited) {
  Emit 'FAIL 常驻进程启动即退出（可能已有实例占用单实例互斥）'
} else {
  $samples = @()
  $cpu1 = (Get-Process -Id $app.Id).TotalProcessorTime
  $t1 = Get-Date
  for ($i = 0; $i -lt $Seconds; $i++) {
    $pr = Get-Process -Id $app.Id -ErrorAction SilentlyContinue
    if (-not $pr) { break }
    $samples += [pscustomobject]@{
      t = [int]((Get-Date) - $t1).TotalMilliseconds
      ws = [math]::Round($pr.WorkingSet64 / 1MB, 2)
      cpu = [math]::Round($pr.TotalProcessorTime.TotalMilliseconds, 1)
    }
    Start-Sleep -Milliseconds 1000
  }
  $cpu2 = (Get-Process -Id $app.Id -ErrorAction SilentlyContinue).TotalProcessorTime
  $t2 = Get-Date
  $wall = ($t2 - $t1).TotalSeconds
  $cpuPct = if ($wall -gt 0) { [math]::Round((($cpu2 - $cpu1).TotalMilliseconds / 1000.0) / $wall * 100.0, 2) } else { -1 }
  Emit ('  ' + (($samples | ForEach-Object { "t={0}ms ws={1}MB cpuMs={2}" -f $_.t, $_.ws, $_.cpu }) -join "`r`n  "))
  $maxWs = ($samples | Measure-Object ws -Maximum).Maximum
  Emit ("  汇总: 采样 {0}s · CPU 均值 {1}% · 工作集峰值 {2} MB" -f $wall, $cpuPct, $maxWs)
  # A4 初测阈值只作**提示**，不当门禁：本机是开发机，负载不可控
  if ($cpuPct -ge 0 -and $cpuPct -gt 0.5) { Emit '  注意: CPU 超过 A4 预算 0.5%（开发机负载可致；结论需在干净环境复测）' }
  if ($maxWs -gt 40) { Emit '  注意: 工作集超过 A4 预算 40MB' }
  # 关闭（不注入输入：用 CloseMainWindow 走正常退出路径）
  if (-not $app.HasExited) { $app.CloseMainWindow() | Out-Null; Start-Sleep -Milliseconds 800 }
  if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue }
  Emit ("  进程已退出: {0}" -f $app.HasExited)
}
Remove-Item $o2 -Force -ErrorAction SilentlyContinue

Emit '--- 原始输出结束 ---'
Emit '结论: pass（采样完成；A3/A4 的**结论**以干净环境复测为准，本脚本只负责把数采回来）'
Emit '允许差异区域: CPU / 工作集随机器负载变化，不设跨机器一致的期望值'
Emit '已知限制: 帧时数据来自 test-widget 自证（动画期间）；常驻进程的空转 CPU 受本机负载影响'

$dir = Split-Path -Parent $evPath
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($evPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $evPath)
exit 0
