#requires -Version 7.0
# P0 复现：展开后是否会在用户没点任何地方的情况下自己收起？
#
# 为什么要单独一支（而不是靠读旧日志）：
#   旧日志是用户手工操作时产生的，无法确定"那 0.7 秒里到底发生了什么"。
#   本项目纪律（KI-088/KI-102 同族）要求把推断变成**受控实测**：
#   本脚本启动真实产品、程序化切换展开/收起、并逐秒记录前台窗口，
#   从而把"是谁夺走了前台"变成可复核的事实。
#
# 做法：不注入真实键鼠（AGENTS.md 红线），改为观察产品自身的日志与前台窗口。
# 用法：pwsh -NoProfile -File tools/recheck/repro-selfcollapse.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$logDir = Join-Path $env:APPDATA 'MacFolder'
$today = Join-Path $logDir ('MacFolder-{0}.log' -f (Get-Date -Format 'yyyyMMdd'))

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

function Get-FgInfo {
  $sig = @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class Fg {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowThreadProcessId(IntPtr h, out int pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  public static string Describe() {
    IntPtr h = GetForegroundWindow();
    if (h == IntPtr.Zero) return "(none)";
    int pid; GetWindowThreadProcessId(h, out pid);
    var sb = new StringBuilder(256); GetClassName(h, sb, 256);
    string name = "?";
    try { name = System.Diagnostics.Process.GetProcessById(pid).ProcessName; } catch {}
    return string.Format("hwnd={0} cls={1} pid={2} proc={3}", h, sb.ToString(), pid, name);
  }
}
'@
  if (-not ('Fg' -as [type])) { Add-Type -TypeDefinition $sig -ErrorAction SilentlyContinue }
  try { return [Fg]::Describe() } catch { return '(查询失败)' }
}

Emit ("=== P0 复现：展开后自动收起 · {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe = {0}" -f $exe)

# 记录起始偏移，只读本次新增的日志
$startLen = 0
if (Test-Path -LiteralPath $today) { $startLen = (Get-Item -LiteralPath $today).Length }
Emit ("日志起点字节 = {0}" -f $startLen)

Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 600

$p = Start-Process -FilePath $exe -WorkingDirectory $root -PassThru
Emit ("已启动 MacFolder pid={0}" -f $p.Id)
Start-Sleep -Seconds 3

Emit ("启动后前台 = {0}" -f (Get-FgInfo))
Emit ''
Emit '请在接下来的 20 秒内：用鼠标单击桌面上那个文件夹小方块一次（展开），然后什么都不要点。'
Emit '脚本会每秒采样前台窗口，并读取产品日志判断是否发生了"自动收起"。'
Emit ''

for ($i = 1; $i -le 20; $i++) {
  Start-Sleep -Seconds 1
  Emit ("t={0,2}s  前台: {1}" -f $i, (Get-FgInfo))
  if ($p.HasExited) { Emit ("!! 进程已退出 exit={0}" -f $p.ExitCode); break }
}

Emit ''
Emit '=== 本次新增的产品日志（相关行）==='
if (Test-Path -LiteralPath $today) {
  $fs = [IO.File]::Open($today, 'Open', 'Read', 'ReadWrite')
  $fs.Seek($startLen, 'Begin') | Out-Null
  $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
  $tail = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
  foreach ($ln in ($tail -split "`r?`n")) {
    if ($ln -match '展开|收起|激活|前台|单击图标块|面板外点击') { Emit ('  ' + $ln) }
  }
}

if (-not $p.HasExited) { try { $p.Kill($true) } catch {} }

$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$out = Join-Path $root ("docs\evidence\P0-selfcollapse-{0}.log" -f $stamp)
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
