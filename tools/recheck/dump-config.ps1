#requires -Version 7.0
# B5 · 配置快照工具（只读，供证据与断言比对）
#
# 为什么单独一支：A11/A14/A15 都要求"落盘正确"，证据里必须给出**落盘那一刻的真实文件内容**。
#   照 AGENTS.md 的编码纪律，读文件一律 [IO.File]::ReadAllText（按 BOM 自动识别），
#   不经过管道（控制台代码页 936 会把 UTF-8 中文解成乱码）。
#
# 用法：
#   pwsh -NoProfile -File tools/recheck/dump-config.ps1 [-Path <folders.json>] [-Label <标题>]
# 退出码：0 = 成功打印；2 = 文件不存在/解析失败（调用方据此判红）

param(
  [string]$Path = '',
  [string]$Label = 'config'
)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

if (-not $Path) { $Path = Join-Path $env:APPDATA 'MacFolder\folders.json' }

if (-not (Test-Path -LiteralPath $Path)) {
  Write-Output "[$Label] MISSING: $Path"
  exit 2
}

try {
  $text = [IO.File]::ReadAllText($Path)
  $j = $text | ConvertFrom-Json -AsHashtable
} catch {
  Write-Output "[$Label] PARSE-FAIL: $($_.Exception.Message)"
  exit 2
}

Write-Output "[$Label] path = $Path"
Write-Output "[$Label] schema = $($j.schema)"
$f = $j.folder
if ($null -eq $f) { Write-Output "[$Label] folder = MISSING"; exit 2 }

Write-Output "[$Label] label = $($f.label)"
Write-Output "[$Label] lastMonitor = $($f.lastMonitor)"
if ($f.Contains('positions')) {
  foreach ($k in ($f.positions.Keys | Sort-Object)) {
    $p = $f.positions[$k]
    Write-Output "[$Label] pos[$k] = ($($p.x),$($p.y))"
  }
}

if (-not $f.Contains('items')) {
  # B5 的关键区分：**未配置**（沿用内置默认）≠ **配置为空**
  Write-Output "[$Label] items = ABSENT (未配置 ⇒ 沿用内置默认条目)"
} else {
  $items = @($f.items)
  Write-Output "[$Label] items.count = $($items.Count)"
  $i = 0
  foreach ($it in $items) {
    $bn = Split-Path -Leaf $it.path
    Write-Output "[$Label] item[$i] order=$($it.order) name=$bn path=$($it.path)"
    $i++
  }
  # order 必须恰为 0..n-1：把"顺序落盘正确"做成可机判的一行
  $orders = @($items | ForEach-Object { [int]$_.order })
  $expect = @(0..([Math]::Max($orders.Count, 1) - 1))
  if ($orders.Count -eq 0) { $ok = $true }
  else {
    $sorted = @($orders | Sort-Object)
    $ok = ($sorted.Count -eq $expect.Count) -and (($sorted -join ',') -eq ($expect -join ','))
  }
  Write-Output "[$Label] order.sequence = $($orders -join ',')  contiguous0toN = $(if ($ok) { 'YES' } else { 'NO' })"
}
Write-Output "[$Label] --- raw (utf8) ---"
Write-Output $text
exit 0
