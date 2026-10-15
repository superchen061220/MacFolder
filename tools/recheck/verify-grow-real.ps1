#requires -Version 7.0
# 真机证据：展开动画期间**真实窗口矩形**是否逐帧长大？
#
# 为什么必须单独采一次（而不是只看探针出的定序截图）：
#   探针的 RenderToSurface 是"程序内驱动渲染"，它证明的是**渲染路径**正确；
#   而用户要的"窗口由小变大"发生在 **产品消息循环**里（TickAnimation → SetWindowPos）。
#   两者的接线若断掉，探针依然全绿（本项目已 12 次踩过"夹具与被测对象分叉"）。
#   本脚本用 EnumWindows + GetWindowRect 以 ~4ms 间隔**外部观测**真实窗口矩形，
#   把"窗口确实在逐帧长大"变成可复核的实测事实。
#
# 用法：pwsh -NoProfile -File tools/recheck/verify-grow-real.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'

$sig = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public class WinProbe {
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr p);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr h);
  delegate bool EnumProc(IntPtr h, IntPtr p);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L,T,R,B; }
  public static IntPtr Find(uint pid, string cls) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, p) => {
      uint wp; GetWindowThreadProcessId(h, out wp);
      if (wp != pid) return true;
      var sb = new StringBuilder(256); GetClassName(h, sb, 256);
      if (sb.ToString() == cls) { found = h; return false; }
      return true;
    }, IntPtr.Zero);
    return found;
  }
  public static string RectOf(IntPtr h) {
    RECT r; if (!GetWindowRect(h, out r)) return "?";
    int w = r.R-r.L, ht = r.B-r.T;
    // ⚠ 本进程（PowerShell）是 **DPI 不感知** 的，Windows 会把 PerMonitorV2 目标窗口的
    //   坐标**虚拟化**（120 DPI 下 ÷1.25）。首版只报原始值，导致"稳定态 324x440"看起来
    //   与产品日志的"目标包围盒 405x550"矛盾，差点被误判成生长没收尾。
    //   这里同时给出物理尺寸：物理 = 虚拟 × dpi/96。
    uint dpi = GetDpiForWindow(h);
    double k = (dpi > 0) ? (dpi / 96.0) : 1.0;
    return string.Format("{0}x{1} 虚拟 / {2}x{3} 物理 (dpi={4})",
                         w, ht, (int)Math.Round(w*k), (int)Math.Round(ht*k), dpi);
  }
  public static bool Visible(IntPtr h) { return IsWindowVisible(h); }
}
'@
if (-not ('WinProbe' -as [type])) { Add-Type -TypeDefinition $sig }

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

Emit ("=== 真机窗口生长观测 · {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 600

# --trial：启动即展开 ⇒ 展开动画在进程起来后立刻播放，便于外部连续采样
#   ⚠ 2026-10-15：**不再传 --force-anim** —— 动画已与系统「动画效果」解耦、**默认自己播**，
#     所以这里用"裸启动"更能证明"用户双击就能看到"，而不是"靠调试开关才有"。
$p = Start-Process -FilePath $exe -ArgumentList '--trial' -WorkingDirectory $root -PassThru
$pid_ = [uint32]$p.Id
Emit ("已启动 pid={0}（--trial：启动即播放展开动画；**未加任何动画开关**）" -f $pid_)

$samples = [System.Collections.Generic.List[string]]::new()
$t0 = Get-Date
$hwnd = [IntPtr]::Zero
while (((Get-Date) - $t0).TotalMilliseconds -lt 1500) {
  if ($hwnd -eq [IntPtr]::Zero) { $hwnd = [WinProbe]::Find($pid_, 'MacFolder.FolderWidget') }
  if ($hwnd -ne [IntPtr]::Zero) {
    $ms = [int]((Get-Date) - $t0).TotalMilliseconds
    $samples.Add(("{0,5}ms  {1}" -f $ms, [WinProbe]::RectOf($hwnd)))
  }
  Start-Sleep -Milliseconds 4
}

Emit ''
Emit ("采样点 {0} 个（窗口句柄 {1}）" -f $samples.Count, $(if ($hwnd -eq [IntPtr]::Zero) { '未找到' } else { '已找到' }))
Emit ''
# 只打印"尺寸发生变化"的那些点 —— 这就是逐帧生长的证据
#   ⚠ 去重键必须取**尺寸字段**：首版取"最后一个空白分隔 token"，而输出尾部是
#     "(dpi=120)"（恒定）⇒ 去重把全部采样并成 1 条，结论假红。这里用正则取物理尺寸。
$prev = ''
$distinct = [System.Collections.Generic.List[string]]::new()
foreach ($s in $samples) {
  $m = [regex]::Match($s, '(\d+x\d+)\s+虚拟\s+/\s+(\d+x\d+)\s+物理')
  $key = if ($m.Success) { $m.Groups[2].Value } else { $s }
  if ($key -ne $prev) { $distinct.Add($s); $prev = $key }
}
Emit '---- 尺寸变化序列（按物理尺寸去重）----'
foreach ($d in $distinct) { Emit ('  ' + $d) }

# 判据：必须出现**多个不同的中间尺寸**（不是"瞬跳终态"）
$sizes = @()
foreach ($d in $distinct) {
  $m = [regex]::Match($d, '(\d+x\d+)\s+虚拟\s+/\s+(\d+x\d+)\s+物理')
  if ($m.Success) { $sizes += $m.Groups[2].Value }
}
$midCount = [Math]::Max(0, $sizes.Count - 2)
$verdict = ($sizes.Count -ge 3) -and ($midCount -ge 1)
Emit ''
Emit ("不同物理尺寸数 = {0}（其中中间尺寸 {1} 个）" -f $sizes.Count, $midCount)
Emit ("=== 结论: {0} ===" -f $(if ($verdict) { '窗口逐帧长大（非瞬跳终态）' } else { '未观测到中间尺寸 —— 需排查' }))

if (-not $p.HasExited) { try { $p.Kill($true) } catch {} }
$out = Join-Path $root ("docs\evidence\ANIM-grow-real-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit $(if ($verdict) { 0 } else { 2 })
