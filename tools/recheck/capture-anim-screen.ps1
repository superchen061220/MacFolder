#requires -Version 7.0
# 真机**屏幕抓帧**：把展开动画期间的屏幕区域连续抓下来，看用户到底看到什么。
#
# 为什么要这一步：前面的证据只证明了两件事 ——
#   ① 探针渲染路径的定序帧正确（RenderToSurface）；
#   ② 窗口矩形确实在逐帧变大（外部 GetWindowRect 观测）。
#   但**用户看到的是"窗口内容"**，而 ULW 合成、位图尺寸与窗口尺寸是否匹配、
#   动画是否真的播放，都可能在两者之间出问题。本项目已 13 次踩过
#   "夹具/观测点正确、用户可见结果不对"。所以这里直接抓屏。
#
# 用法：pwsh -NoProfile -File tools/recheck/capture-anim-screen.ps1
#   强制播放动画（默认）：  $env:MF_FORCE_ANIM='1'
#   不强制（对照，走系统降级）：$env:MF_FORCE_ANIM='0'
#   ⚠ 不用 param([bool]) —— harness 传参时会被转成 String 而报类型转换错误（实测）。
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.Drawing

$ForceAnim = ($env:MF_FORCE_ANIM -ne '0')

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$tag  = if ($ForceAnim) { 'with-force-anim' } else { 'no-force-anim' }
$outDir = Join-Path $env:TEMP ("mf-anim-screen-" + $tag)
if (Test-Path -LiteralPath $outDir) { Remove-Item -LiteralPath $outDir -Recurse -Force }
New-Item -ItemType Directory -Path $outDir -Force | Out-Null

Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 600

$argv = @('--trial')
if ($ForceAnim) { $argv += '--force-anim' }
$p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $root -PassThru
Write-Output ("启动 pid={0}  args={1}" -f $p.Id, ($argv -join ' '))

# 抓屏区域：屏幕左上角一大块（挂件默认在 (0,0) 附近并向右下展开到 405x550@120dpi）
$rx = 0; $ry = 0; $rw = 700; $rh = 760
$sw = [System.Windows.Forms.SystemInformation]::VirtualScreen
$t0 = Get-Date
$n = 0
$saved = @()
while (((Get-Date) - $t0).TotalMilliseconds -lt 1400) {
  $bmp = New-Object System.Drawing.Bitmap($rw, $rh)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($rx, $ry, 0, 0, (New-Object System.Drawing.Size($rw, $rh)))
  $g.Dispose()
  $ms = [int]((Get-Date) - $t0).TotalMilliseconds
  $f = Join-Path $outDir ("f{0:d4}-{1:d4}ms.png" -f $n, $ms)
  $bmp.Save($f, [System.Drawing.Imaging.ImageFormat]::Png)
  $saved += [pscustomobject]@{ File = $f; Ms = $ms; Bytes = (Get-Item $f).Length }
  $bmp.Dispose()
  $n++
}

if (-not $p.HasExited) { try { $p.Kill($true) } catch {} }

Write-Output ("抓帧 {0} 张 → {1}" -f $n, $outDir)
# 体积变化说明画面在变（内容从"只有块"变成"完整面板"）
$prev = -1
Write-Output '---- 画面体积变化（体积变化 = 屏幕内容确实在变）----'
foreach ($s in $saved) {
  if ($prev -lt 0 -or [Math]::Abs($s.Bytes - $prev) -gt 500) {
    Write-Output ("  {0,5}ms  {1,8} bytes" -f $s.Ms, $s.Bytes)
    $prev = $s.Bytes
  }
}
$distinct = ($saved | Group-Object Bytes).Count
Write-Output ("不同画面数 = {0} / {1}" -f $distinct, $n)
