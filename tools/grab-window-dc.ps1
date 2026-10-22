param([long]$Hwnd, [Parameter(Mandatory = $true)][string]$Out)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class GWD {
  [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetWindowDC(IntPtr h);
  [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("gdi32.dll")] public static extern IntPtr CreateCompatibleDC(IntPtr dc);
  [DllImport("gdi32.dll")] public static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int w, int h);
  [DllImport("gdi32.dll")] public static extern IntPtr SelectObject(IntPtr dc, IntPtr o);
  [DllImport("gdi32.dll")] public static extern bool DeleteObject(IntPtr o);
  [DllImport("gdi32.dll")] public static extern bool DeleteDC(IntPtr dc);
  [DllImport("gdi32.dll")] public static extern bool BitBlt(IntPtr d, int x, int y, int w, int h, IntPtr s, int sx, int sy, uint rop);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  public static IntPtr Grab(IntPtr h, out int w, out int hh) {
    SetThreadDpiAwarenessContext(new IntPtr(-4));
    RECT r; w = 0; hh = 0;
    if (!GetWindowRect(h, out r)) return IntPtr.Zero;
    w = r.Right - r.Left; hh = r.Bottom - r.Top;
    if (w <= 0 || hh <= 0) return IntPtr.Zero;
    IntPtr sdc = GetWindowDC(h);
    if (sdc == IntPtr.Zero) sdc = GetDC(IntPtr.Zero);
    IntPtr mdc = CreateCompatibleDC(sdc);
    IntPtr bmp = CreateCompatibleBitmap(sdc, w, hh);
    IntPtr old = SelectObject(mdc, bmp);
    bool ok = BitBlt(mdc, 0, 0, w, hh, sdc, 0, 0, 0x00CC0020);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    ReleaseDC(h, sdc);
    if (!ok) { DeleteObject(bmp); return IntPtr.Zero; }
    return bmp;
  }
}
'@
$w = 0; $h = 0
$hb = [GWD]::Grab([IntPtr]$Hwnd, [ref]$w, [ref]$h)
if ($hb -eq [IntPtr]::Zero) { throw "grab failed" }
try {
  $img = [System.Drawing.Image]::FromHbitmap($hb)
  $img.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
  $img.Dispose()
  Write-Output "saved $Out ${w}x${h}"
} finally { [void][GWD]::DeleteObject($hb) }
