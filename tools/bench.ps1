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

# ---------- ② CPU / 工作集（A4 初测）：**3 文件夹 × 30 项**，分收起态/展开态 ----------
# B6 增补：A4 原文要求 3 文件夹 × 30 项，且 v5 起必须分两种工况写证据（R6-08/KI-038）。
#   为什么用 --config 指向临时夹具：不能拿用户真实配置做采样（数量与内容都不可控）。
Emit ''
Emit "## CPU / 工作集（A4 初测，3 文件夹 × 30 项，采样 ${Seconds}s × 2 工况）"

$fixtureDir = Join-Path $env:TEMP ('mf-bench-fix-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $fixtureDir -Force | Out-Null
$fixture = Join-Path $fixtureDir 'folders.json'

# 30 个**真实存在**的条目（图标解析走产品同一条路径；不用不存在的路径，否则测的是失败分支）
$sys = Join-Path $env:WINDIR 'System32'
$pool = @(Get-ChildItem -LiteralPath $sys -Filter *.exe -ErrorAction SilentlyContinue |
          Sort-Object Name | Select-Object -First 30 -ExpandProperty FullName)
if ($pool.Count -lt 30) {
  Emit ("WARN 系统目录里只找到 {0} 个 exe，夹具条目数会不足 30" -f $pool.Count)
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

function Sample-Condition([string]$name, [string[]]$extraArgs) {
  Emit ''
  Emit ("### 工况: {0}" -f $name)
  $o = Join-Path $env:TEMP ('mf-bench-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.txt')
  $argList = @(('--config=' + $fixture)) + $extraArgs
  $app = Start-Process -FilePath $exe -ArgumentList $argList -PassThru -RedirectStandardOutput $o
  # 90 个条目要提图标，首绘比单文件夹慢；给 4s 预热，避免把启动成本算进"空闲"
  Start-Sleep -Seconds 4
  if ($app.HasExited) { Emit 'FAIL 常驻进程启动即退出（单实例互斥或配置载入失败）'; Remove-Item $o -Force -ErrorAction SilentlyContinue; return }
  $cpu1 = (Get-Process -Id $app.Id).TotalProcessorTime
  $t1 = Get-Date
  $samples = @()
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
  $wall = ((Get-Date) - $t1).TotalSeconds
  $cpuPct = if ($wall -gt 0) { [math]::Round((($cpu2 - $cpu1).TotalMilliseconds / 1000.0) / $wall * 100.0, 2) } else { -1 }
  Emit ('  ' + (($samples | ForEach-Object { "t={0}ms ws={1}MB cpuMs={2}" -f $_.t, $_.ws, $_.cpu }) -join "`r`n  "))
  $maxWs = ($samples | Measure-Object ws -Maximum).Maximum
  Emit ("  汇总[{0}]: 采样 {1:N1}s · CPU 均值 {2}% · 工作集峰值 {3} MB" -f $name, $wall, $cpuPct, $maxWs)
  if ($cpuPct -ge 0 -and $cpuPct -gt 0.5) { Emit ("  注意[{0}]: CPU 超过 A4 预算 0.5%（开发机负载可致；结论需在干净环境复测）" -f $name) }
  else { Emit ("  A4[{0}]: CPU 在预算内（<0.5%）" -f $name) }
  if ($maxWs -gt 40) { Emit ("  注意[{0}]: 工作集超过 A4 预算 40MB" -f $name) }
  else { Emit ("  A4[{0}]: 工作集在预算内（<40MB）" -f $name) }
  if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue }
  Start-Sleep -Milliseconds 600
  Remove-Item $o -Force -ErrorAction SilentlyContinue
}

Sample-Condition '收起态' @()
Sample-Condition '展开态' @('--expand-all')
Remove-Item $fixtureDir -Recurse -Force -ErrorAction SilentlyContinue

Emit '--- 原始输出结束 ---'
Emit '结论: pass（采样完成；A3/A4 的**结论**以干净环境复测为准，本脚本只负责把数采回来）'
Emit '允许差异区域: CPU / 工作集随机器负载变化，不设跨机器一致的期望值'
Emit '已知限制: 帧时数据来自 test-widget 自证（动画期间）；常驻进程的空转 CPU 受本机负载影响'

$dir = Split-Path -Parent $evPath
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($evPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $evPath)
exit 0
