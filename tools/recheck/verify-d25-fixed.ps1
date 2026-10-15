#requires -Version 7.0
# D25 真机验证：用**窗口消息**走产品拖动路径，把挂件拖到工作区最左，然后截屏量对齐。
# 纪律：只对本进程外的**本项目自己的窗口**发消息（PostMessage，非系统级注入）；
#       不使用 SendInput / mouse_event / SetCursorPos（附录 C 第 1 条红线）。
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.Drawing

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class MfWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr ctx);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ScreenToClient(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L,T,R,B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X,Y; }
  public const uint WM_LBUTTONDOWN = 0x0201, WM_MOUSEMOVE = 0x0200, WM_LBUTTONUP = 0x0202;
  public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
[void][MfWin]::SetProcessDpiAwarenessContext([IntPtr](-4))

$h = [MfWin]::FindWindowW('MacFolder.FolderWidget', [NullString]::Value)
if ($h -eq [IntPtr]::Zero) { Write-Output 'FAIL 未找到挂件'; exit 2 }

function Pump([int]$ms) {
  $t0 = Get-Date
  while (((Get-Date) - $t0).TotalMilliseconds -lt $ms) {
    Start-Sleep -Milliseconds 5
  }
}

$r = New-Object MfWin+RECT
[void][MfWin]::GetWindowRect($h, [ref]$r)
Write-Output ("拖动前 win = ({0},{1})-({2},{3})" -f $r.L, $r.T, $r.R, $r.B)

# 块中心（真机几何：块 = win.left + 30，因标签带 120、块 60、块在窗口中居中）
$bx = $r.L + 30
$by = $r.T + 30

# 按下 → 移动（越过阈值）→ 抬起到目标：把锚点移到最左
#   目标窗口左上 ≈ 2 - 13 = -11（anchor.x=2 时 win.left = -11）
$dx = (-11) - $r.L
$ty = $r.T
# 屏幕坐标 → 客户区坐标
$p = New-Object MfWin+POINT
$p.X = $bx; $p.Y = $by
[void][MfWin]::ScreenToClient($h, [ref]$p)
[void][MfWin]::PostMessageW($h, [MfWin]::WM_LBUTTONDOWN, [IntPtr]1, [MfWin]::LP($p.X, $p.Y))
Pump 60
# 分几步移动，模拟真实拖动
for ($i = 1; $i -le 4; $i++) {
  $mx = $bx + [int]($dx * $i / 4)
  $q = New-Object MfWin+POINT
  $q.X = $mx; $q.Y = $by
  [void][MfWin]::ScreenToClient($h, [ref]$q)
  [void][MfWin]::PostMessageW($h, [MfWin]::WM_MOUSEMOVE, [IntPtr]1, [MfWin]::LP($q.X, $q.Y))
  Pump 40
}
# 抬起
$e = New-Object MfWin+POINT
$e.X = $bx + $dx; $e.Y = $by
[void][MfWin]::ScreenToClient($h, [ref]$e)
[void][MfWin]::PostMessageW($h, [MfWin]::WM_LBUTTONUP, [IntPtr]0, [MfWin]::LP($e.X, $e.Y))
Pump 300

[void][MfWin]::GetWindowRect($h, [ref]$r)
Write-Output ("拖动后 win = ({0},{1})-({2},{3})" -f $r.L, $r.T, $r.R, $r.B)

# 截该窗口区域
$pad = 12
$rx = [Math]::Max(0, $r.L - $pad); $ry = [Math]::Max(0, $r.T - $pad)
$rw = ($r.R - $r.L) + ($pad*2); $rh = ($r.B - $r.T) + ($pad*2)
$bmp = New-Object System.Drawing.Bitmap($rw, $rh)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($rx, $ry, 0, 0, $bmp.Size)
$g.Dispose()
$out = Join-Path $env:TEMP 'mf-d25-fixed-leftmost.png'
$bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
Write-Output ("截图: {0}  ({1}x{2})" -f $out, $rw, $rh)
Write-Output ("块在图中 x ≈ {0}..{1}（中心 {2}）" -f ($r.L+30-$rx), ($r.L+90-$rx), ($r.L+60-$rx))
