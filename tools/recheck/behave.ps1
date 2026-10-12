# B1 复检 · 行为与退出码测试（不改仓库任何文件）
#   T-A 常驻实例"正常关闭"后的退出码（b1-selftest 只查进程是否退出，从不查退出码）
#   T-B 坏参数 --probe-bogus 的行为（是否静默转入常驻并挂住）
#   T-C WorkerW 计数：探针每次运行是否继续新建 WorkerW（累积副作用）
#   T-D 第二实例退出码 + 转发分支
#   T-E 无 APPDATA/只读目录下的退出码
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$repo = 'C:\Users\19155\Desktop\MacFolder'
$exe  = Join-Path $env:TEMP 'mf-recheck\build\bin\MacFolder.exe'
$out  = Join-Path $env:TEMP 'mf-recheck'
$cfgDir = Join-Path $env:APPDATA 'MacFolder'
$cfg  = Join-Path $cfgDir 'folders.json'

Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Text;
public class MfW {
  public delegate bool EnumProc(IntPtr h, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static int CloseAll(uint targetPid) {
    int n = 0;
    EnumWindows((h,l)=>{ uint pid; GetWindowThreadProcessId(h, out pid);
      if (pid == targetPid) { PostMessage(h, 0x0010, IntPtr.Zero, IntPtr.Zero); n++; } return true; }, IntPtr.Zero);
    return n;
  }
  public static int CountClass(string cls) {
    int n = 0;
    EnumWindows((h,l)=>{ var sb = new StringBuilder(256); GetClassName(h, sb, 256);
      if (sb.ToString() == cls) n++; return true; }, IntPtr.Zero);
    return n;
  }
}
'@

function P([string]$s) { Write-Output $s }

P '===== T-A 常驻实例关闭后的退出码 ====='
$o1 = Join-Path $out 'res-a.out.txt'
$p1 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o1
Start-Sleep -Seconds 4
if ($p1.HasExited) { P ("实例提前退出，exit={0}（异常）" -f $p1.ExitCode) }
else {
  $n = [MfW]::CloseAll([uint32]$p1.Id)
  P ("已向 {0} 个窗口投递 WM_CLOSE" -f $n)
  $waited = $p1.WaitForExit(10000)
  P ("10s 内退出 = {0}" -f $waited)
  if ($waited) {
    P ("★ T-A 常驻实例退出码 = {0}  (0x{1:X8})" -f $p1.ExitCode, $p1.ExitCode)
    P ("   期望 0；非 0 说明退出路径异常（std::thread 未 join → std::terminate 会得到 3 / 0xC0000409）")
  } else { $p1.Kill(); P '未退出，已强杀' }
}
if (Test-Path -LiteralPath $o1) {
  $raw = [IO.File]::ReadAllBytes($o1)
  $txt = if ($raw.Length -gt 3 -and $raw[1] -eq 0) { [Text.Encoding]::Unicode.GetString($raw) } else { [Text.Encoding]::UTF8.GetString($raw) }
  ($txt -split "`r?`n" | Where-Object { $_ -match '退出|落盘|启动|失败' } | Select-Object -Last 6) | ForEach-Object { P ('  | ' + $_) }
}

P ''
P '===== T-B 坏参数 --probe-bogus ====='
$o2 = Join-Path $out 'res-b.out.txt'
$p2 = Start-Process -FilePath $exe -ArgumentList '--probe-bogus' -PassThru -RedirectStandardOutput $o2
Start-Sleep -Seconds 4
P ("4s 后仍存活 = {0}（True = 静默转入常驻并挂住，没有报错也没有退出）" -f (-not $p2.HasExited))
if (-not $p2.HasExited) { [MfW]::CloseAll([uint32]$p2.Id) | Out-Null; $p2.WaitForExit(8000) | Out-Null }
if (-not $p2.HasExited) { $p2.Kill() }
if (Test-Path -LiteralPath $o2) {
  $raw = [IO.File]::ReadAllBytes($o2)
  $txt = if ($raw.Length -gt 3 -and $raw[1] -eq 0) { [Text.Encoding]::Unicode.GetString($raw) } else { [Text.Encoding]::UTF8.GetString($raw) }
  P ("输出行数 = {0}；内容：" -f (($txt -split "`r?`n").Count))
  ($txt -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -First 4) | ForEach-Object { P ('  | ' + $_) }
}

P ''
P '===== T-C WorkerW 计数（探针每次运行是否新建）====='
$w0 = [MfW]::CountClass('WorkerW')
P ("基线 WorkerW = {0}" -f $w0)
for ($i = 1; $i -le 3; $i++) {
  & $exe --probe-desktop-layer *> (Join-Path $out ("res-c-$i.txt"))
  $w = [MfW]::CountClass('WorkerW')
  P ("第 {0} 次 --probe-desktop-layer 之后 WorkerW = {1}" -f $i, $w)
}
P ("→ 净增 {0} 个（每个探针进程都会让 explorer 新建一个 WorkerW）" -f ([MfW]::CountClass('WorkerW') - $w0))

P ''
P '===== T-D 第二实例退出码 ====='
$o3 = Join-Path $out 'res-d1.out.txt'
$p3 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o3
Start-Sleep -Seconds 4
$o4 = Join-Path $out 'res-d2.out.txt'
$p4 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o4
Start-Sleep -Seconds 4
P ("首实例存活 = {0}" -f (-not $p3.HasExited))
P ("第二实例已退出 = {0}  exit={1}" -f $p4.HasExited, $p4.ExitCode)
[MfW]::CloseAll([uint32]$p3.Id) | Out-Null
$p3.WaitForExit(8000) | Out-Null
if (-not $p3.HasExited) { $p3.Kill() }
P ("首实例退出码 = {0}" -f $p3.ExitCode)

P ''
P '===== T-E 配置不可写（把 folders.json 设为只读目录不存在时）====='
# 只读属性文件：CreateFileW CREATE_ALWAYS 对只读文件会失败(ERROR_ACCESS_DENIED)
if (Test-Path -LiteralPath $cfg) {
  (Get-Item -LiteralPath $cfg).IsReadOnly = $true
  P '已把 folders.json 设为只读'
  $o5 = Join-Path $out 'res-e.out.txt'
  $p5 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o5
  Start-Sleep -Seconds 4
  [MfW]::CloseAll([uint32]$p5.Id) | Out-Null
  $p5.WaitForExit(8000) | Out-Null
  if (-not $p5.HasExited) { $p5.Kill() } else { P ("只读配置下退出码 = {0}" -f $p5.ExitCode) }
  if (Test-Path -LiteralPath $o5) {
    $raw = [IO.File]::ReadAllBytes($o5)
    $txt = if ($raw.Length -gt 3 -and $raw[1] -eq 0) { [Text.Encoding]::Unicode.GetString($raw) } else { [Text.Encoding]::UTF8.GetString($raw) }
    ($txt -split "`r?`n" | Where-Object { $_ -match '落盘|失败|ERR' }) | ForEach-Object { P ('  | ' + $_) }
  }
  (Get-Item -LiteralPath $cfg).IsReadOnly = $false
} else { P '（无 folders.json，跳过）' }
