#requires -Version 7.0
# D24 真机验证（只读）：从截屏量出挂件块的实际像素位置，与"格内水平居中"的理论值对比。
# 不注入输入、不改窗口。
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.Drawing

# PMv2（与产品日志同坐标系）
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class DpiCtx2 {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr ctx);
}
'@
[void][DpiCtx2]::SetProcessDpiAwarenessContext([IntPtr](-4))

# 从产品日志取最新 anchor 与格口
$log = Join-Path $env:APPDATA 'MacFolder\MacFolder-20261015.log'
$line = (Get-Content $log -Encoding utf8 | Where-Object { $_ -match 'relayout .*expanded=0' } | Select-Object -Last 1)
if (-not $line) { Write-Output 'FAIL 未找到 relayout 日志行'; exit 2 }
Write-Output ("日志: " + $line.Trim())

$mAnchor = [regex]::Match($line, 'anchor=\((\d+),(\d+)\)-\((\d+),(\d+)\)')
if (-not $mAnchor.Success) { Write-Output 'FAIL 解析 anchor 失败'; exit 2 }
$ax = [int]$mAnchor.Groups[1].Value; $ay = [int]$mAnchor.Groups[2].Value
$axr = [int]$mAnchor.Groups[3].Value; $ayr = [int]$mAnchor.Groups[4].Value
$grid = $axr - $ax
Write-Output ("格口: ({0},{1}) 边长 {2}px" -f $ax, $ay, $grid)

# 截屏（含挂件周边）
$bmp = New-Object System.Drawing.Bitmap(1920, 1200)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen(0, 0, 0, 0, $bmp.Size)
$g.Dispose()
$snap = Join-Path $env:TEMP 'mf-d24-verify.png'
$bmp.Save($snap, [System.Drawing.Imaging.ImageFormat]::Png)
Write-Output ("截屏: {0}" -f $snap)

# 在该格口范围内找"块"的水平边界：块是半透明深色玻璃（比动漫壁纸暗），
#   但更稳的判据 = 找**窗口边框**：块有 1px 亮边（rgba(255,255,255,.34)）。
# 这里用更简单可靠的判据：块左右两侧应各自有"非块"区域 —— 
# 直接统计一行里"明显比邻域暗"的连续区段。
function ScanRow([int]$y, [int]$x0, [int]$x1) {
  $vals = @()
  for ($x = $x0; $x -le $x1; $x++) {
    $p = $bmp.GetPixel($x, $y)
    $vals += [pscustomobject]@{ X = $x; Lum = ($p.R + $p.G + $p.B) / 3.0 }
  }
  return $vals
}

# 块垂直中心行
$blockTopTheory = $ay + 8      # kCollapsedTopPadDip=6 DIP @120dpi → 8px（引擎显式四舍五入）
$blockMidY = $blockTopTheory + 30
Write-Output ''
Write-Output ("理论（水平居中）: 块左 = {0} + ( {1} - 60 )/2 = {2}；块顶 = {3} + 8 = {4}" -f `
  $ax, $grid, ($ax + [int](($grid - 60) / 2)), $ay, $blockTopTheory)

# 找块的水平边界：块的**玻璃底色是深色半透明**，在动漫壁纸上通常明显更暗；
# 用"沿行找最暗的连续 60px 区段"定位块中心。
$row = ScanRow $blockMidY ($ax - 40) ($ax + $grid + 40)
$best = $null; $bestSum = [double]::MaxValue
for ($s = 0; $s -lt $row.Count - 60; $s++) {
  $sum = 0.0
  for ($k = 0; $k -lt 60; $k++) { $sum += $row[$s + $k].Lum }
  if ($sum -lt $bestSum) { $bestSum = $sum; $best = $row[$s].X }
}
Write-Output ''
Write-Output ("实测（沿 y={0} 找最暗连续 60px 区段）: 块左 ≈ {1}" -f $blockMidY, $best)
Write-Output ("  与理论左缘偏差 = {0}px" -f ($best - ($ax + [int](($grid - 60) / 2))))
Write-Output ("  若首版（贴左上）则块左应 = {0}，实测 {1} ⇒ {2}" -f $ax, $best, $(if ([Math]::Abs($best - $ax) -lt 8) { '仍是贴左上（未修好）' } else { '已离开左上角' }))
$bmp.Dispose()
