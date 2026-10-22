param(
  [int]$X = 250, [int]$Y = 220, [int]$W = 300, [int]$H = 300,
  [Parameter(Mandatory = $true)][string]$Out
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
if (-not ('MFAudit.Dpi' -as [type])) {
  Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class MFAuditDpi {
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr ctx);
  [DllImport("user32.dll")] public static extern int GetDpiForSystem();
}
'@
}
# DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = -4；改线程上下文，使 GDI 坐标按物理像素
[void][MFAuditDpi]::SetThreadDpiAwarenessContext([IntPtr](-4))
$bmp = New-Object System.Drawing.Bitmap($W, $H, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($X, $Y, 0, 0, (New-Object System.Drawing.Size($W, $H)), [System.Drawing.CopyPixelOperation]::SourceCopy)
$g.Dispose()
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
Write-Output "saved $Out ($W x $H at $X,$Y) dpiSystem=$([MFAuditDpi]::GetDpiForSystem())"
