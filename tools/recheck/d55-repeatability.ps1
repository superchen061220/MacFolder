#requires -Version 7.0
# D55 独立复检 · 补充判定一：夹具**可重复性**对照
#
# 为什么必须做：B1（morphContainerAsPanel）破坏后三支门禁全绿，但落盘帧里有 19 张与
#   控制组不同、另有 23 个文件名只在控制组出现（名字带实时动画分位 `expandframe-q####_i###`）。
#   两种解释必须分开：
#     (a) 破坏真的改了画面（⇒ 门禁对该缺陷不敏感 = 覆盖缺口）；
#     (b) 夹具本身跑一次变一次（⇒ 那些差异归因不了，B1 的结论要按"审计轨迹不判别"讲）。
#   判定办法：**同一份 exe、不改任何源码，连跑两遍** test-widget，逐 PNG 比。
#
# 用法：pwsh -NoProfile -File tools/recheck/d55-repeatability.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exePath = Join-Path $root 'build\bin\MacFolder.exe'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\D55-repeatability-{0}.log" -f $stamp)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }
function Read-TextShared([string]$p) {
  for ($i = 0; $i -lt 30; $i++) {
    try {
      if (-not (Test-Path -LiteralPath $p)) { return '' }
      $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
      return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}
function Run-Widget([string]$tag) {
  $d = Join-Path $env:TEMP ('mf-gate-' + $tag + '-test-widget')
  if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $d -Force | Out-Null
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $o = Join-Path $env:TEMP ($tag + '-rep.out.txt')
  $e = Join-Path $env:TEMP ($tag + '-rep.err.txt')
  $p = Start-Process -FilePath $exePath -ArgumentList @(('--test-widget=' + $d)) -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  return $d
}
function PngMap([string]$dir) {
  $m = @{}
  if (-not (Test-Path -LiteralPath $dir)) { return $m }
  foreach ($f in Get-ChildItem -LiteralPath $dir -Recurse -Filter *.png) {
    $rel = $f.FullName.Substring($dir.Length)
    $m[$rel] = (Get-FileHash $f.FullName -Algorithm SHA256).Hash
  }
  return $m
}
function Cmp([string]$a, [string]$b) {
  $ma = PngMap $a; $mb = PngMap $b
  $same = 0; $diff = 0; $onlyA = 0; $onlyB = 0
  foreach ($k in $ma.Keys) {
    if (-not $mb.ContainsKey($k)) { $onlyA++; continue }
    if ($ma[$k] -eq $mb[$k]) { $same++ } else { $diff++ }
  }
  foreach ($k in $mb.Keys) { if (-not $ma.ContainsKey($k)) { $onlyB++ } }
  return [pscustomobject]@{ A = $a; B = $b; Same = $same; Diff = $diff; OnlyA = $onlyA; OnlyB = $onlyB }
}
function ReportLines([string]$dir, [string]$pattern) {
  $rep = Get-ChildItem -LiteralPath $dir -Recurse -Filter 'widget-report.txt' -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not $rep) { return @('<无报告>') }
  $t = [IO.File]::ReadAllText($rep.FullName, [Text.Encoding]::UTF8)
  return @($t -split "`r?`n" | Where-Object { $_ -match $pattern })
}

Emit ("=== D55 复检补充判定一：夹具可重复性对照 at {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe = {0}" -f $exePath)
Emit ("exe sha256 = {0}" -f (Get-FileHash -LiteralPath $exePath -Algorithm SHA256).Hash)
Emit ''
Emit '同一份 exe、不改任何源码，连跑两遍 test-widget（rep1 / rep2）：'
$d1 = Run-Widget 'd55rep1'
Emit ("  rep1 产物目录: {0}" -f $d1)
$d2 = Run-Widget 'd55rep2'
Emit ("  rep2 产物目录: {0}" -f $d2)
Emit ("  rep1 PNG 数={0}  rep2 PNG 数={1}" -f (Get-ChildItem $d1 -Recurse -Filter *.png).Count, (Get-ChildItem $d2 -Recurse -Filter *.png).Count)
Emit ''

function Show([string]$label, [string]$a, [string]$b) {
  $r = Cmp $a $b
  Emit ("  {0}: 逐字节相同={1}  不同={2}  仅前者有={3}  仅后者有={4}" -f $label, $r.Same, $r.Diff, $r.OnlyA, $r.OnlyB)
}

Emit '--- 两遍之间（衡量夹具自身不确定度）---'
Show 'rep1 ↔ rep2' $d1 $d2
Emit ''
Emit '--- 与已发生的各次门禁产物对照（含控制组 ctl 与两个"未被抓到"的破坏 B1 / B4）---'
$refs = @(
  @{ N = 'ctl（控制组，B1/B4 之前）'; D = (Join-Path $env:TEMP 'mf-gate-d55ctl-test-widget') },
  @{ N = 'B1（morphContainerAsPanel 破坏）'; D = (Join-Path $env:TEMP 'mf-gate-d55B1-test-widget') },
  @{ N = 'B4（D48 y 收敛破坏）'; D = (Join-Path $env:TEMP 'mf-gate-d55B4-test-widget') }
)
foreach ($r in $refs) { Show ('rep1 ↔ ' + $r.N) $d1 $r.D }
Emit ''
Emit '--- 关键判据的**实测读数**逐次对照（看夹具是否稳定、破坏是否真的动了被测量）---'
$pats = 'D48 文字相对图标的偏移|形变全程采样|D53b 收起端过冲帧|D54 节拍源|D54 平滑度'
$tags = @('d55rep1', 'd55rep2', 'd55ctl', 'd55B1', 'd55B4')
foreach ($pat in ($pats -split '\|')) {
  Emit ("  [{0}]" -f $pat)
  foreach ($t in $tags) {
    $dir = Join-Path $env:TEMP ('mf-gate-' + $t + '-test-widget')
    foreach ($l in (ReportLines $dir $pat)) { Emit ("    {0,-9} {1}" -f $t, $l.Trim()) }
  }
}
Emit ''
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
