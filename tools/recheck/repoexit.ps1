# 复核：仓库自带 build\bin\MacFolder.exe 是否同样以 0xC0000409 退出
$ErrorActionPreference='Continue'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
$exe = 'C:\Users\19155\Desktop\MacFolder\build\bin\MacFolder.exe'
$out = Join-Path $env:TEMP 'mf-recheck\repo-exit.txt'

Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public class MfEx {
  public delegate bool EnumProc(IntPtr h, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static int CloseAll(uint t){ int n=0; EnumWindows((h,l)=>{ uint p; GetWindowThreadProcessId(h,out p);
    if(p==t){ PostMessage(h,0x0010,IntPtr.Zero,IntPtr.Zero); n++; } return true; }, IntPtr.Zero); return n; }
}
'@ -ErrorAction SilentlyContinue

Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 700

Write-Output ("被测 exe = {0}" -f $exe)
Write-Output ("大小 = {0} 字节  时间 = {1}" -f (Get-Item $exe).Length, (Get-Item $exe).LastWriteTime)

$p = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $out
Start-Sleep -Seconds 4
Write-Output ("启动后存活 = {0}" -f (-not $p.HasExited))
[MfEx]::CloseAll([uint32]$p.Id) | Out-Null
if ($p.WaitForExit(15000)) {
  Write-Output ("★ 仓库 exe 正常关闭后的退出码 = {0}   (0x{1:X8})" -f $p.ExitCode, $p.ExitCode)
} else { $p.Kill(); Write-Output '未在 15s 内退出' }
Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force
