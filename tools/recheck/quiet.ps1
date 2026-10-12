# 干净、可控的单实例与退出码实验
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$exe = Join-Path $env:TEMP 'mf-recheck\build\bin\MacFolder.exe'
$out = Join-Path $env:TEMP 'mf-recheck'

Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Text;
public class MfQ {
  public delegate bool EnumProc(IntPtr h, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static int CloseAll(uint pidTarget) {
    int n=0; EnumWindows((h,l)=>{ uint p; GetWindowThreadProcessId(h,out p);
      if(p==pidTarget){ PostMessage(h,0x0010,IntPtr.Zero,IntPtr.Zero); n++; } return true; }, IntPtr.Zero);
    return n; }
}
'@

function Kill-All { Get-Process MacFolder -ErrorAction SilentlyContinue | ForEach-Object { $_.Kill(); $_.WaitForExit(3000) | Out-Null } ; Start-Sleep -Milliseconds 500 }
function ReadLog([string]$p) {
  if (-not (Test-Path -LiteralPath $p)) { return '' }
  $raw=[IO.File]::ReadAllBytes($p)
  if ($raw.Length -lt 2) { return '' }
  if ($raw[1] -eq 0) { return [Text.Encoding]::Unicode.GetString($raw) }
  return [Text.Encoding]::UTF8.GetString($raw)
}

Write-Output '===== P1 常驻实例：正常关闭 → 退出码 ====='
Kill-All
$o1 = Join-Path $out 'q1.out.txt'
$p1 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o1
Start-Sleep -Seconds 4
Write-Output ("启动后存活 = {0}  pid={1}" -f (-not $p1.HasExited), $p1.Id)
$n = [MfQ]::CloseAll([uint32]$p1.Id)
Write-Output ("投递 WM_CLOSE 到 {0} 个窗口" -f $n)
$exited = $p1.WaitForExit(15000)
Write-Output ("15s 内退出 = {0}" -f $exited)
if ($exited) {
  Write-Output ("★ 退出码 = {0}   (0x{1:X8})" -f $p1.ExitCode, $p1.ExitCode)
  if ($p1.ExitCode -ne 0) { Write-Output '  → 非 0：退出路径异常（候选：std::thread 未 join → std::terminate → abort）' }
} else { $p1.Kill() }
Write-Output '--- 日志尾部 ---'
(ReadLog $o1) -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -Last 8 | ForEach-Object { Write-Output ('  | ' + $_) }

Write-Output ''
Write-Output '===== P2 无遗留进程时：首个实例是否 Primary ====='
Kill-All
Write-Output ("启动前 MacFolder 进程数 = {0}" -f @(Get-Process MacFolder -ErrorAction SilentlyContinue).Count)
$o2 = Join-Path $out 'q2.out.txt'
$p2 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o2
Start-Sleep -Seconds 4
Write-Output ("第一个实例存活 = {0}" -f (-not $p2.HasExited))
$t2 = ReadLog $o2
$isSecondary = $t2 -match '已是运行中的实例'
Write-Output ("它的日志出现『已是运行中的实例』= {0}" -f $isSecondary)
if ($isSecondary) { Write-Output '  → 与预期不符（此时无任何 MacFolder 进程，应当 Primary）' }
Kill-All

Write-Output ''
Write-Output '===== P3 坏参数 --probe-bogus：应当报错并给非 0 退出码 ====='
Kill-All
$o3 = Join-Path $out 'q3.out.txt'
$p3 = Start-Process -FilePath $exe -ArgumentList '--probe-bogus' -PassThru -RedirectStandardOutput $o3
Start-Sleep -Seconds 4
Write-Output ("4s 后仍存活 = {0}" -f (-not $p3.HasExited))
if ($p3.HasExited) { Write-Output ("退出码 = {0}" -f $p3.ExitCode) }
else {
  Write-Output '  → 静默转入常驻（无任何"未知参数"提示）——托盘常驻是合法行为，但坏参数应可被发现'
  [MfQ]::CloseAll([uint32]$p3.Id) | Out-Null
  if (-not $p3.WaitForExit(8000)) { $p3.Kill() }
}
Write-Output ("日志是否提到未知参数 = {0}" -f ((ReadLog $o3) -match '未知|unknown|无效'))
Kill-All

Write-Output ''
Write-Output '===== P4 单实例转发（真双实例）====='
Kill-All
$o4 = Join-Path $out 'q4a.out.txt'
$p4 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o4
Start-Sleep -Seconds 4
Write-Output ("首实例存活 = {0}" -f (-not $p4.HasExited))
$o5 = Join-Path $out 'q4b.out.txt'
$p5 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o5
Start-Sleep -Seconds 4
Write-Output ("第二实例已退出 = {0}  退出码 = {1}" -f $p5.HasExited, $p5.ExitCode)
(ReadLog $o5) -split "`r?`n" | Where-Object { $_.Trim() } | ForEach-Object { Write-Output ('  2nd| ' + $_) }
if (-not $p4.HasExited) { [MfQ]::CloseAll([uint32]$p4.Id) | Out-Null; if (-not $p4.WaitForExit(10000)) { $p4.Kill() } }
Write-Output ("首实例退出码 = {0}" -f $p4.ExitCode)
Kill-All
