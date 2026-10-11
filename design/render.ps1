#requires -Version 7.0
# MacFolder UI 样板 —— 渲染脚本（设计稿用，非产品代码）
# 用途：把 MacFolder-UI样板-v1.html 渲染成 PNG 效果图
# 用法：pwsh -NoProfile -File render.ps1
param(
  [string]$Html = (Join-Path $PSScriptRoot 'MacFolder-UI样板-v1.html'),
  [int]$Width = 1440,
  [int]$Height = 900
)

$ErrorActionPreference = 'Continue'

$edge = @(
  'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',
  'C:\Program Files\Microsoft\Edge\Application\msedge.exe'
) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1

if (-not $edge) { Write-Output 'FAIL: 未找到 msedge.exe'; exit 1 }
if (-not (Test-Path -LiteralPath $Html)) { Write-Output ("FAIL: 找不到 {0}" -f $Html); exit 1 }

# 第三方库就位检查
$lib = Join-Path (Split-Path $PSScriptRoot -Parent) 'third_party\liquid-glass\liquid-glass.umd.min.js'
if (-not (Test-Path -LiteralPath $lib)) { Write-Output ("FAIL: 缺少第三方库 {0}" -f $lib); exit 1 }

$base = [System.Uri]::new((Resolve-Path -LiteralPath $Html).Path).AbsoluteUri
$profile = Join-Path $env:TEMP ('mf-render-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
Write-Output ("edge    : {0}" -f $edge)
Write-Output ("html    : {0}" -f $base)
Write-Output ("size    : {0}x{1}" -f $Width, $Height)
Write-Output ''

# 每张图：文件名 / URL 查询串 / 说明
$shots = @(
  @{ f = 'MacFolder-UI样板-v1-01-收起态.png';       q = '?hud=0&pos=120,360';                                     d = '桌面常驻：收起态（图标内 3×3 微预览）' },
  @{ f = 'MacFolder-UI样板-v1-02-展开态.png';       q = '?state=expanded&hud=0&pos=120,300';                      d = '单击展开：3×3 网格（14 项 → 2 页，底部分页圆点）' },
  @{ f = 'MacFolder-UI样板-v1-03-浅色4x4.png';      q = '?state=expanded&grid=4x4&theme=light&hud=0&pos=120,220'; d = '浅色主题 + 4×4 网格' },
  @{ f = 'MacFolder-UI样板-v1-04-规格标注.png';     q = '?state=expanded&spec=1&pos=420,300';                     d = '规格标注：尺寸/圆角/间距/动效参数' },
  @{ f = 'MacFolder-UI样板-v1-05-空态.png';         q = '?state=expanded&empty=1&hud=0&pos=120,300';              d = '空文件夹：拖入提示' },
  @{ f = 'MacFolder-UI样板-v1-06-窗口覆盖.png';     q = '?state=expanded&win=1&hud=0&pos=120,300';                d = 'z 序：普通窗口应完整遮住挂件' },
  @{ f = 'MacFolder-UI样板-v1-07-目标丢失.png';     q = '?state=expanded&missing=1&hud=0&pos=120,300';            d = '失效条目：灰显 + 警告徽标' },
  @{ f = 'MacFolder-UI样板-v1-08-向右展开.png';     q = '?state=expanded&expand=right&hud=0&pos=90,330';          d = '展开方向：向右（供对比）' }
)

$fail = 0
foreach ($s in $shots) {
  $out = Join-Path $PSScriptRoot $s.f
  if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
  $url = $base + $s.q
  & $edge '--headless=new' '--disable-gpu' '--hide-scrollbars' '--force-device-scale-factor=1' `
          '--virtual-time-budget=3000' ("--window-size={0},{1}" -f $Width, $Height) `
          ("--user-data-dir={0}" -f $profile) ("--screenshot={0}" -f $out) $url 2>&1 | Out-Null
  if (Test-Path -LiteralPath $out) {
    $f = Get-Item -LiteralPath $out
    Add-Type -AssemblyName System.Drawing -ErrorAction SilentlyContinue
    $dim = ''
    try { $img = [System.Drawing.Image]::FromFile($f.FullName); $dim = ("{0}x{1}" -f $img.Width, $img.Height); $img.Dispose() } catch { $dim = 'dim?' }
    Write-Output ("OK   {0,-42} {1,9} bytes  {2}  — {3}" -f $s.f, $f.Length, $dim, $s.d)
  } else {
    Write-Output ("FAIL {0,-42} — {1}" -f $s.f, $s.d)
    $fail++
  }
}

Remove-Item -LiteralPath $profile -Recurse -Force -ErrorAction SilentlyContinue
Write-Output ''
if ($fail -gt 0) { Write-Output ("done. 失败 {0} 张。" -f $fail); exit 2 }
Write-Output 'done.'
