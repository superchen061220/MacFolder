#requires -Version 7.0
# 审计用：启动 MacFolder（临时配置）、定位挂件窗口、按 1~2ms 轮询窗口矩形（动画轨迹）、可发送点击消息。
# 纪律：不注入全局键鼠；只对本进程自己创建的窗口发 PostMessage。
param(
  [Parameter(Mandatory = $true)][ValidateSet('start', 'click', 'watch', 'info', 'rect', 'stop')][string]$Action,
  [string]$Config = '',
  [string]$Out = '',
  [int]$DurationMs = 700,
  [int]$PickX = -1,
  [int]$Index = 0,
  [int]$ClickAtMs = -1,
  [ValidateSet('inside', 'outside')][string]$ClickMode = 'inside'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$pidFile = Join-Path $env:TEMP 'mf-audit-live.pid'

if (-not ('MFAudit.Win' -as [type])) {
  Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace MFAudit {
  public static class Win {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr GetDesktopWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr ctx);

    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    public static void DpiAware() { SetThreadDpiAwarenessContext(new IntPtr(-4)); }

    public static List<IntPtr> WindowsOf(int pid, string cls) {
      var list = new List<IntPtr>();
      EnumProc cb = (h, l) => {
        uint p; GetWindowThreadProcessId(h, out p);
        if (p == (uint)pid) {
          var sb = new StringBuilder(256); GetClassName(h, sb, 256);
          if ((cls == null || cls.Length == 0 || sb.ToString() == cls) && !list.Contains(h)) list.Add(h);
        }
        return true;
      };
      EnumWindows(cb, IntPtr.Zero);
      // 挂件会 SetParent 到 WorkerW（桌面层）⇒ 不是顶层窗口，EnumWindows 看不到；补一次全树枚举
      EnumChildWindows(GetDesktopWindow(), cb, IntPtr.Zero);
      return list;
    }
  }
}
'@
}
[MFAudit.Win]::DpiAware()

function Get-Widgets {
  if (-not (Test-Path $pidFile)) { throw "no pid file" }
  $p = [int](Get-Content $pidFile)
  $hs = [MFAudit.Win]::WindowsOf($p, 'MacFolder.FolderWidget')
  if ($hs.Count -eq 0) { throw "widget window not found for pid $p" }
  return $hs
}

function Get-Widget {
  $hs = @(Get-Widgets)
  $pick = $null
  if ($PickX -ge 0) {
    $best = [int]::MaxValue
    foreach ($h in $hs) {
      $r = New-Object MFAudit.Win+RECT; [void][MFAudit.Win]::GetWindowRect($h, [ref]$r)
      $d = [math]::Abs($r.Left - $PickX)
      if ($d -lt $best) { $best = $d; $pick = $h }
    }
  } else {
    $pick = $hs[[math]::Min($Index, $hs.Count - 1)]
  }
  return $pick
}

switch ($Action) {
  'start' {
    if (-not $Config) { throw "-Config required" }
    $p = Start-Process -FilePath $exe -ArgumentList @("--config=$Config") -PassThru
    Set-Content -LiteralPath $pidFile -Value $p.Id -Encoding ascii
    Write-Output "started pid=$($p.Id)"
  }
  'info' {
    $p = [int](Get-Content $pidFile)
    Get-Process -Id $p | Select-Object Id,StartTime,Responding
    Get-Widgets | ForEach-Object {
      $sb = [Text.StringBuilder]::new(256); [void][MFAudit.Win]::GetClassName($_, $sb, 256)
      $r = New-Object MFAudit.Win+RECT; [void][MFAudit.Win]::GetWindowRect($_, [ref]$r)
      "{0} cls={1} vis={2} rect=({3},{4})-({5},{6}) size={7}x{8}" -f $_, $sb, [MFAudit.Win]::IsWindowVisible($_), $r.Left, $r.Top, $r.Right, $r.Bottom, ($r.Right-$r.Left), ($r.Bottom-$r.Top)
    }
  }
  'rect' {
    $h = Get-Widget
    $r = New-Object MFAudit.Win+RECT; [void][MFAudit.Win]::GetWindowRect($h, [ref]$r)
    "hwnd=$h rect=({0},{1})-({2},{3}) size={4}x{5}" -f $r.Left, $r.Top, $r.Right, $r.Bottom, ($r.Right-$r.Left), ($r.Bottom-$r.Top)
  }
  'click' {
    $h = Get-Widget
    $r = New-Object MFAudit.Win+RECT; [void][MFAudit.Win]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $hh = $r.Bottom - $r.Top
    # 收起态：块在窗口上部，点块中心（label 在下方）
    $x = [int]($w / 2); $y = [int]($w * 0.30)
    $lp = [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF))
    [void][MFAudit.Win]::PostMessage($h, 0x0200, [IntPtr]0, $lp)
    [void][MFAudit.Win]::PostMessage($h, 0x0201, [IntPtr]1, $lp)
    Start-Sleep -Milliseconds 30
    [void][MFAudit.Win]::PostMessage($h, 0x0202, [IntPtr]0, $lp)
    Write-Output "clicked hwnd=$h at client ($x,$y) rect=($($r.Left),$($r.Top))-($($r.Right),$($r.Bottom))"
  }
  'watch' {    if (-not $Out) { throw "-Out required" }
    $h = Get-Widget
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $rows = [System.Collections.Generic.List[string]]::new()
    $rows.Add('t_ms,left,top,right,bottom,w,h')
    $clicked = $false; $downAt = -1
    while ($sw.Elapsed.TotalMilliseconds -lt $DurationMs) {
      $t = $sw.Elapsed.TotalMilliseconds
      $r = New-Object MFAudit.Win+RECT
      [void][MFAudit.Win]::GetWindowRect($h, [ref]$r)
      $rows.Add(('{0:F1},{1},{2},{3},{4},{5},{6}' -f $t, $r.Left, $r.Top, $r.Right, $r.Bottom, ($r.Right-$r.Left), ($r.Bottom-$r.Top)))
      if ($ClickAtMs -ge 0 -and -not $clicked -and $t -ge $ClickAtMs) {
        $w = $r.Right - $r.Left
        if ($ClickMode -eq 'inside') {
          $x = [int]($w / 2); $y = [int]($w * 0.30)
        } else {
          # 面板外：客户区坐标负值 ⇒ ClientToScreen 落在窗口左侧外面（模拟"点外部"）
          $x = -400; $y = 40
        }
        $lp = [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF))
        [void][MFAudit.Win]::PostMessage($h, 0x0200, [IntPtr]0, $lp)
        [void][MFAudit.Win]::PostMessage($h, 0x0201, [IntPtr]1, $lp)
        $downAt = $t
        $clicked = $true
      }
      if ($clicked -and $downAt -ge 0 -and $t - $downAt -ge 30) {
        $w = $r.Right - $r.Left
        if ($ClickMode -eq 'inside') { $x = [int]($w / 2); $y = [int]($w * 0.30) } else { $x = -400; $y = 40 }
        $lp = [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF))
        [void][MFAudit.Win]::PostMessage($h, 0x0202, [IntPtr]0, $lp)
        $downAt = -1
      }
      Start-Sleep -Milliseconds 1
    }
    [IO.File]::WriteAllText($Out, ($rows -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
    Write-Output "samples=$($rows.Count-1) -> $Out"
  }
  'stop' {
    if (Test-Path $pidFile) {
      $p = [int](Get-Content $pidFile)
      Stop-Process -Id $p -Force -ErrorAction SilentlyContinue
      Start-Sleep -Milliseconds 300
      Remove-Item -LiteralPath $pidFile -Force -ErrorAction SilentlyContinue
      Write-Output "stopped pid=$p"
    }
  }
}
