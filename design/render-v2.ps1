#requires -Version 7.0
# MacFolder UI 样板 v2（液态玻璃）—— 渲染脚本（设计稿用，非产品代码）
# 用途：把 MacFolder-UI样板-v2.html 渲染成 PNG 效果图
# 用法：pwsh -NoProfile -File render-v2.ps1
# 依赖：本机已装 Microsoft Edge（无头渲染）；样板引用 ../third_party/liquid-glass/（见其 PROVENANCE.md）
param(
  [string]$Html = (Join-Path $PSScriptRoot 'MacFolder-UI样板-v2.html'),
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

# 第三方库就位检查（样板靠它出折射；缺了会静默降级为模糊，必须显式报错）
$lib = Join-Path (Split-Path $PSScriptRoot -Parent) 'third_party\liquid-glass\liquid-glass.umd.min.js'
if (-not (Test-Path -LiteralPath $lib)) { Write-Output ("FAIL: 缺少第三方库 {0}" -f $lib); exit 1 }

$base = [System.Uri]::new((Resolve-Path -LiteralPath $Html).Path).AbsoluteUri
$profile = Join-Path $env:TEMP ('mf-render-v2-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
Write-Output ("edge    : {0}" -f $edge)
Write-Output ("html    : {0}" -f $base)
Write-Output ("lib     : {0}" -f $lib)
Write-Output ("size    : {0}x{1}" -f $Width, $Height)
Write-Output ''

# 每张图：文件名 / URL 查询串 / 说明
$shots = @(
  @{ f = 'MacFolder-UI样板-v2-01-收起态.png';        q = '?hud=0&pos=120,360';                                                    d = '桌面常驻收起态：玻璃方块 + 3×3 微预览' },
  @{ f = 'MacFolder-UI样板-v2-02-展开态.png';        q = '?state=expanded&hud=0&pos=120,300';                                     d = '单击展开：单层液态玻璃面板（14 项 → 2 页）' },
  @{ f = 'MacFolder-UI样板-v2-03-浅色4x4.png';       q = '?state=expanded&grid=4x4&theme=light&hud=0&pos=120,220';                d = '浅色主题 + 4×4（玻璃 tint/描边随主题切换）' },
  @{ f = 'MacFolder-UI样板-v2-04-规格标注.png';      q = '?state=expanded&spec=1&pos=420,300';                                    d = '规格标注：玻璃物理参数 + 产品端 Direct2D 效果映射' },
  @{ f = 'MacFolder-UI样板-v2-05-空态.png';          q = '?state=expanded&empty=1&hud=0&pos=120,300';                             d = '空文件夹：拖入提示' },
  @{ f = 'MacFolder-UI样板-v2-06-窗口覆盖.png';      q = '?state=expanded&win=1&hud=0&pos=120,300';                               d = 'z 序：普通窗口应完整遮住挂件' },
  @{ f = 'MacFolder-UI样板-v2-07-目标丢失.png';      q = '?state=expanded&missing=1&hud=0&pos=120,300';                           d = '失效条目：灰显 + 警告徽标' },
  @{ f = 'MacFolder-UI样板-v2-08-向右展开.png';      q = '?state=expanded&expand=right&hud=0&pos=90,330';                         d = '展开方向：向右（供对比）' },
  @{ f = 'MacFolder-UI样板-v2-09-设置面板.png';      q = '?state=expanded&settings=1&hud=0&pos=90,300';                           d = 'v2 新增：设置面板（玻璃底板 + 克制自绘控件）' },
  @{ f = 'MacFolder-UI样板-v2-10-玻璃控件.png';      q = '?controls=1&hud=0&legend=0&pos=1180,250';                               d = 'v2 新增：开源玻璃控件（开关/滑块/按钮/输入框，直接套用）' },
  @{ f = 'MacFolder-UI样板-v2-11-材质对照.png';      q = '?mat=1&hud=0&pos=1180,250';                                             d = 'v2 新增：同背景下 传统毛玻璃 vs 液态玻璃（证明折射生效）' }
)

$fail = 0
foreach ($s in $shots) {
  $out = Join-Path $PSScriptRoot $s.f
  if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
  $errLog = Join-Path $env:TEMP ('mf-render-' + [guid]::NewGuid().ToString('N').Substring(0,8) + '.err')
  # KI-013：统一挂固定时钟，重出图可与归档 PNG 逐像素对比（除右下 24x9 px 时钟区外一致）
  $url = $base + $s.q + '&clock=12:26'
  & $edge '--headless=new' '--disable-gpu' '--hide-scrollbars' '--force-device-scale-factor=1' `
          '--virtual-time-budget=4000' ("--window-size={0},{1}" -f $Width, $Height) `
          ("--user-data-dir={0}" -f $profile) ("--screenshot={0}" -f $out) $url 2> $errLog | Out-Null
  Remove-Item -LiteralPath $errLog -Force -ErrorAction SilentlyContinue
  # 渲染脚本健壮性：只看 Test-Path 不查退出码会被"Edge 已退出但没出图"骗过
  if ($LASTEXITCODE -ne 0) { Write-Output ("FAIL {0,-44} — Edge 退出码 {1}" -f $s.f, $LASTEXITCODE); $fail++; continue }
  if (Test-Path -LiteralPath $out) {
    $f = Get-Item -LiteralPath $out
    Add-Type -AssemblyName System.Drawing -ErrorAction SilentlyContinue
    $dim = ''
    try { $img = [System.Drawing.Image]::FromFile($f.FullName); $dim = ("{0}x{1}" -f $img.Width, $img.Height); $img.Dispose() } catch { $dim = 'dim?' }
    Write-Output ("OK   {0,-44} {1,9} bytes  {2}  — {3}" -f $s.f, $f.Length, $dim, $s.d)
  } else {
    Write-Output ("FAIL {0,-44} — {1}" -f $s.f, $s.d)
    $fail++
  }
}

Remove-Item -LiteralPath $profile -Recurse -Force -ErrorAction SilentlyContinue
Write-Output ''
if ($fail -gt 0) { Write-Output ("done. 失败 {0} 张。" -f $fail); exit 2 }
Write-Output 'done.'
