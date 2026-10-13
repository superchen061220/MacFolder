#requires -Version 7.0
# 图标 PNG 内容复检（补 b2-selftest 的空白：自检只断言"PNG 非 0 字节"，
# 从不检查 PNG 里到底有没有真实像素 —— 全透明/全黑/尺寸错误的图也会让自检全绿）。
# 用法：pwsh -NoProfile -File tools/recheck/inspect-icon-png.ps1 [-Dir <图标目录>]
# 退出码：0 = 有内容且尺寸正常；2 = 发现空图/尺寸异常

param([string]$Dir = '')

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

if (-not $Dir) {
  $root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
  $Dir = Join-Path $root 'docs\evidence\B2-icons-out\icon-cache'
}
if (-not (Test-Path -LiteralPath $Dir)) { Write-Output "FAIL 目录不存在: $Dir"; exit 2 }

Add-Type -AssemblyName System.Drawing

$bad = 0
$stats = [System.Collections.Generic.List[string]]::new()
$files = @(Get-ChildItem -LiteralPath $Dir -Filter *.png | Sort-Object Name)
Write-Output ("目录: {0}（{1} 个 PNG）" -f $Dir, $files.Count)

foreach ($f in $files) {
  $bmp = $null
  try { $bmp = [System.Drawing.Bitmap]::FromFile($f.FullName) }
  catch { $bad++; Write-Output ("FAIL 无法解码 {0}: {1}" -f $f.Name, $_.Exception.Message); continue }
  try {
    $opaque = 0; $minA = 255; $colors = [System.Collections.Generic.HashSet[int]]::new()
    for ($y = 0; $y -lt $bmp.Height; $y++) {
      for ($x = 0; $x -lt $bmp.Width; $x++) {
        $c = $bmp.GetPixel($x, $y)
        if ($c.A -lt $minA) { $minA = $c.A }
        if ($c.A -gt 0) {
          $opaque++
          [void]$colors.Add(($c.R -shl 16) -bor ($c.G -shl 8) -bor $c.B)
        }
      }
    }
    $line = ("{0,-46} {1,3}x{2,-3} 不透明像素={3,-6} 颜色数={4,-5} minAlpha={5}" -f $f.Name, $bmp.Width, $bmp.Height, $opaque, $colors.Count, $minA)
    Write-Output $line
    $stats.Add($line)
    if ($bmp.Width -ne 96 -or $bmp.Height -ne 96) { $bad++; Write-Output ("FAIL 尺寸不是 96x96: {0}" -f $f.Name) }
    if ($opaque -eq 0) { $bad++; Write-Output ("FAIL 全透明图（无任何像素）: {0}" -f $f.Name) }
    if ($opaque -gt 0 -and $colors.Count -lt 2) { $bad++; Write-Output ("FAIL 单色图（内容可疑）: {0}" -f $f.Name) }
  } finally { $bmp.Dispose() }
}

Write-Output ''
Write-Output ("结论: {0}（异常 {1} 个）" -f ($(if ($bad -eq 0) { 'pass' } else { 'fail' })), $bad)
Write-Output '允许差异区域: 具体像素计数与调色板可随系统图标版本变化；本脚本只判"有内容 / 尺寸正确 / 非单色"'
if ($bad -gt 0) { exit 2 }
exit 0
