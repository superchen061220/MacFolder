# 刷新率与合成周期实测（只读）
# 为什么必须查：抖动判据的基准是"1.5 个刷新周期"。若实际刷新率变了（掉到 60Hz），
# 则 8.33ms 的期望值本身就是错的 —— 会把"正常"判成"抖动"。
param()
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class Dx {
  [StructLayout(LayoutKind.Sequential)]
  public struct DEVMODE {
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
    public short dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
    public int dmFields;
    public int dmPositionX, dmPositionY, dmDisplayOrientation, dmDisplayFixedOutput;
    public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
    public short dmLogPixels;
    public int dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
    public int dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2;
    public int dmPanningWidth, dmPanningHeight;
  }
  [DllImport("user32.dll")] public static extern bool EnumDisplaySettings(string dev, int mode, ref DEVMODE dm);
}
"@

Write-Host '=== 活动显示模式（EnumDisplaySettings ENUM_CURRENT_SETTINGS = -1） ==='
$dm = New-Object Dx+DEVMODE
$dm.dmSize = [short][Runtime.InteropServices.Marshal]::SizeOf([type][Dx+DEVMODE])
if ([Dx]::EnumDisplaySettings($null, -1, [ref]$dm)) {
  Write-Host ("  分辨率      : {0} x {1}" -f $dm.dmPelsWidth, $dm.dmPelsHeight)
  Write-Host ("  刷新率      : {0} Hz" -f $dm.dmDisplayFrequency)
  Write-Host ("  刷新周期    : {0:F2} ms" -f (1000.0 / [double]$dm.dmDisplayFrequency))
  Write-Host ("  抖动判据阈值: 间隔 > 1.5 x 周期 = {0:F2} ms 才算抖动" -f (1.5 * 1000.0 / [double]$dm.dmDisplayFrequency))
} else {
  Write-Host '  EnumDisplaySettings 失败'
}

Write-Host ''
Write-Host '=== 所有可用刷新率 ==='
$freqs = @()
$dm2 = New-Object Dx+DEVMODE
$dm2.dmSize = [short][Runtime.InteropServices.Marshal]::SizeOf([type][Dx+DEVMODE])
$i = 0
while ([Dx]::EnumDisplaySettings($null, $i, [ref]$dm2)) {
  if ($dm2.dmPelsWidth -eq $dm.dmPelsWidth -and $dm2.dmPelsHeight -eq $dm.dmPelsHeight) {
    $freqs += $dm2.dmDisplayFrequency
  }
  $i++
  if ($i -gt 2000) { break }
}
$freqs = $freqs | Sort-Object -Unique
Write-Host ("  {0}" -f ($freqs -join ', '))
