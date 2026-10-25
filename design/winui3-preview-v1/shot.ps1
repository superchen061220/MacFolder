param([string]$Extra = '', [string]$Out = 'preview.png')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class WP {
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[WP]::SetProcessDPIAware() | Out-Null
$exe = Join-Path $PSScriptRoot 'bin\Release\net8.0-windows10.0.19041.0\win-x64\WinUi3Preview.exe'
$args = @()
if ($Extra) { $args += $Extra }
$p = Start-Process -FilePath $exe -ArgumentList $args -PassThru
Start-Sleep -Milliseconds 2400
$p.Refresh()
$h = $p.MainWindowHandle
if ($h -eq [IntPtr]::Zero) { throw 'no main window' }
$r = New-Object WP+RECT
[WP]::GetWindowRect($h, [ref]$r) | Out-Null
$w = $r.R - $r.L; $hh = $r.B - $r.T
$bmp = New-Object System.Drawing.Bitmap($w, $hh)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size($w, $hh)))
$path = Join-Path $PSScriptRoot $Out
$bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose()
"shot=$path rect=$($r.L),$($r.T),$($r.R),$($r.B) size=${w}x${hh}"
Start-Sleep -Milliseconds 200
Stop-Process -Id $p.Id -Force
