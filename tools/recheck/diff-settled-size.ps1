#requires -Version 7.0
# 差分测试：带/不带展开动画时的**稳定态窗口尺寸**是否一致？
#
# 动机（2026-10-15）：真机外部观测发现稳定态窗口是 324x440，而产品日志的目标包围盒是 405x550。
#   需要区分两种可能：
#     ① 我的"窗口生长"逻辑把它停在了中间态（我的回归）；
#     ② 与生长无关的既有现象（例如窗口尺寸被别处重设）。
#   做法：控制变量 —— 只改"是否播放动画"（--force-anim 有/无），其余完全相同。
#     若两者稳定态尺寸相同 ⇒ 与生长无关；若不同 ⇒ 生长逻辑没有收尾到终态。
#
# 用法：pwsh -NoProfile -File tools/recheck/diff-settled-size.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'

$sig = @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class SettleProbe {
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr p);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  delegate bool EnumProc(IntPtr h, IntPtr p);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L,T,R,B; }
  public static string Find(uint pid) {
    IntPtr f = IntPtr.Zero;
    EnumWindows((h, p) => {
      uint wp; GetWindowThreadProcessId(h, out wp);
      var sb = new StringBuilder(256); GetClassName(h, sb, 256);
      if (wp == pid && sb.ToString() == "MacFolder.FolderWidget") { f = h; return false; }
      return true;
    }, IntPtr.Zero);
    if (f == IntPtr.Zero) return "not found";
    RECT r; GetWindowRect(f, out r);
    return string.Format("{0}x{1}", r.R-r.L, r.B-r.T);
  }
}
'@
if (-not ('SettleProbe' -as [type])) { Add-Type -TypeDefinition $sig }

function Measure-Settled([string[]]$extraArgs) {
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 500
  $p = Start-Process -FilePath $exe -ArgumentList $extraArgs -WorkingDirectory $root -PassThru
  Start-Sleep -Seconds 3
  $r = [SettleProbe]::Find([uint32]$p.Id)
  if (-not $p.HasExited) { try { $p.Kill($true) } catch {} }
  return $r
}

$a = Measure-Settled @('--trial', '--force-anim')   # 播放动画
$b = Measure-Settled @('--trial')                   # 不播放动画（时长归零，直接落终态）
$c = Measure-Settled @()                           # 收起态（不展开）

Write-Output ("A) --trial --force-anim（有动画）  稳定态 = {0}" -f $a)
Write-Output ("B) --trial（无动画，直接落终态）   稳定态 = {0}" -f $b)
Write-Output ("C) 无参数（收起态）               稳定态 = {0}" -f $c)
Write-Output ''
if ($a -eq $b) {
  Write-Output "结论：两者一致 ⇒ 稳定态尺寸与「是否播放动画」无关（生长逻辑未把它停在中间态）"
  exit 0
} else {
  Write-Output "结论：**不一致** ⇒ 生长逻辑没有收尾到终态（我的回归，必须修）"
  exit 2
}
