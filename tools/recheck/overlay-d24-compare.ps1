#requires -Version 7.0
# D24 对照图（只读）：生成"修复后 + 格线 + 真实图标参照"的对照图，供人工复核。
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.Drawing

$snap = Join-Path $env:TEMP 'mf-d24-verify.png'
$bmp = [System.Drawing.Bitmap]::FromFile($snap)
$g = [System.Drawing.Graphics]::FromImage($bmp)

# 产品参数（取自日志）
$ax = 380; $ay = 384; $grid = 95; $block = 60
$padX = [int](($grid - $block) / 2)     # 17
$padY = 8

# 格线（青色）
$penGrid = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(200, 0, 220, 255)), 1
for ($k = 0; $k -le 20; $k++) { $x = $k * 95; if ($x -le $bmp.Width) { $g.DrawLine($penGrid, $x, 0, $x, $bmp.Height) } }
for ($k = 0; $k -le 12; $k++) { $y = $k * 128; if ($y -le $bmp.Height) { $g.DrawLine($penGrid, 0, $y, $bmp.Width, $y) } }

# 本格格口（黄框）+ 块理论位置（绿框）+ 首版位置（品红框，供对比）
$penCell = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 255, 220, 0)), 2
$g.DrawRectangle($penCell, $ax, $ay, $grid, $grid)
$penNow = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 0, 255, 0)), 2
$g.DrawRectangle($penNow, ($ax + $padX), ($ay + $padY), $block, $block)
$penOld = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(200, 255, 0, 255)), 2
$g.DrawRectangle($penOld, $ax, $ay, $block, $block)

$g.Dispose()
$out = Join-Path $env:TEMP 'mf-d24-overlay.png'
$bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
Write-Output ("对照图: {0}" -f $out)
Write-Output ("黄框 = 吸附格口 ({0},{1}) {2}x{2}" -f $ax, $ay, $grid)
Write-Output ("绿框 = 修复后块位置 ({0},{1})  左留白={2} 上留白={3}" -f ($ax + $padX), ($ay + $padY), $padX, $padY)
Write-Output ("品红框 = 首版块位置（贴左上） ({0},{1})  左留白=0" -f $ax, $ay)
