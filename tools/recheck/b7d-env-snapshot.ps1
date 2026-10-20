# 干扰源清单 + 抖动基线（只读诊断，不改任何东西）
# 目的：判定"抖动率门禁间歇性报红"是环境干扰还是代码问题。
param()
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

Write-Host '=== 1) 当前进程与资源占用 ==='
$procs = Get-Process | Where-Object { $_.CPU -gt 0 } | Sort-Object CPU -Descending | Select-Object -First 15
$procs | ForEach-Object {
  Write-Host ("  {0,-28} pid={1,-7} cpu={2,8:F1}s" -f $_.ProcessName, $_.Id, $_.CPU)
}

Write-Host ''
Write-Host '=== 2) 按进程名聚合（谁最可能抢合成器） ==='
Get-Process | Group-Object ProcessName | Sort-Object { ($_.Group | Measure-Object CPU -Sum).Sum } -Descending |
  Select-Object -First 10 | ForEach-Object {
    $sum = ($_.Group | Measure-Object CPU -Sum).Sum
    Write-Host ("  {0,-28} n={1,-3} cpu={2,8:F1}s" -f $_.Name, $_.Count, $sum)
  }

Write-Host ''
Write-Host '=== 3) 显示与合成相关状态 ==='
try {
  $refresh = (Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBasicDisplayParams -ErrorAction Stop)
  Write-Host ("  monitor entries: {0}" -f ($refresh | Measure-Object).Count)
} catch { Write-Host '  (monitor wmi unavailable)' }
Write-Host ("  CPU total load: {0}%" -f (Get-CimInstance Win32_Processor | Measure-Object LoadPercentage -Average).Average)

Write-Host ''
Write-Host '=== 4) 本机 GPU 进程 ==='
$gpu = Get-Process | Where-Object { $_.ProcessName -match 'dwm|nvcontainer|amdow|RadeonSoftware' } |
       Select-Object ProcessName, Id, CPU
if ($gpu) { $gpu | ForEach-Object { Write-Host ("  {0,-24} pid={1,-7} cpu={2,8:F1}s" -f $_.ProcessName, $_.Id, $_.CPU) } }
else { Write-Host '  (none)' }
