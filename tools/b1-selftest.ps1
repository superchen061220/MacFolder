#requires -Version 7.0
# B1 自检 · 位置持久化往返 + 单实例 + 干净退出
# 用法：pwsh -NoProfile -File tools/b1-selftest.ps1
# 退出码：0 = 全过；2 = 有失败
#
# 为什么要写成文件：Add-Type 类型不跨 pwsh 调用存活；而这段自检需要
#   "启动 → 改窗口位置 → 干净退出 → 读回配置" 的完整往返（B1 实测踩过：只读退出前的
#   GetWindowRect 会拿到 0,0，因为窗口可能已被 WM_CLOSE 销毁）。

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path $PSScriptRoot -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$cfg  = Join-Path $env:APPDATA 'MacFolder\folders.json'

if (-not (Test-Path -LiteralPath $exe)) { Write-Output "FAIL 找不到 exe: $exe"; exit 2 }

Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Text;
public class MfWin {
  public delegate bool EnumProc(IntPtr h, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  // 按类名找属于指定进程的窗口
  public static IntPtr FindByClass(uint targetPid, string cls) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h,l)=>{
      uint pid; GetWindowThreadProcessId(h, out pid);
      if (pid != targetPid) return true;
      var sb = new StringBuilder(256); GetClassName(h, sb, 256);
      if (sb.ToString() == cls) { found = h; return false; }
      return true;
    }, IntPtr.Zero);
    return found;
  }
  public static int CloseAll(uint targetPid) {
    int n = 0;
    EnumWindows((h,l)=>{
      uint pid; GetWindowThreadProcessId(h, out pid);
      if (pid == targetPid) { PostMessage(h, 0x0010, IntPtr.Zero, IntPtr.Zero); n++; }
      return true;
    }, IntPtr.Zero);
    return n;
  }
}
'@

$bad = 0
function Check([string]$name, [bool]$ok, [string]$detail) {
  if ($ok) { Write-Output ("OK   {0,-34} {1}" -f $name, $detail) }
  else { Write-Output ("FAIL {0,-34} {1}" -f $name, $detail); $script:bad++ }
}

Write-Output '--- B1 自检：位置持久化 / 单实例 / 干净退出 ---'

# 从干净状态开始
Remove-Item -LiteralPath $cfg -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath "$cfg.bak" -Force -ErrorAction SilentlyContinue

$o1 = Join-Path $env:TEMP ('mf-b1-self-' + [guid]::NewGuid().ToString('N').Substring(0,6) + '.txt')
$p1 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o1
Start-Sleep -Seconds 3
Check '首实例启动' (-not $p1.HasExited) '进程存活'

# 把挂件窗口挪到一个非默认位置（也用 SetWindowPos，模拟拖动后的位置变化）
$widget = [MfWin]::FindByClass([uint32]$p1.Id, 'MacFolder.FolderWidget')
Check '找到挂件窗口' ($widget -ne [IntPtr]::Zero) ("hwnd=" + $widget)
$movedTo = $null
if ($widget -ne [IntPtr]::Zero) {
  # 目标位置刻意避开默认值 (200,200) 与工作区边界，且不太小以免被 clamp
  $tx = 333; $ty = 277
  [MfWin]::SetWindowPos($widget, [IntPtr]::Zero, $tx, $ty, 0, 0, 0x0001 -bor 0x0004) | Out-Null  # NOSIZE|NOZORDER
  Start-Sleep -Milliseconds 700
  $r = New-Object MfWin+RECT
  [MfWin]::GetWindowRect($widget, [ref]$r) | Out-Null
  $movedTo = @($r.Left, $r.Top)
  Check '窗口已移动' (($r.Left -eq $tx) -and ($r.Top -eq $ty)) ("实际=(" + $r.Left + "," + $r.Top + ")")
}

# 单实例：第二个实例必须立即退出并转发
$o2 = Join-Path $env:TEMP ('mf-b1-self2-' + [guid]::NewGuid().ToString('N').Substring(0,6) + '.txt')
$p2 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o2
Start-Sleep -Seconds 3
Check '第二实例自行退出' ($p2.HasExited) '单实例互斥生效'
$t2 = if (Test-Path $o2) { [IO.File]::ReadAllText($o2, [Text.Encoding]::Unicode) } else { '' }
Check '第二实例走转发分支' ($t2 -match '已是运行中的实例') (($t2 -split "`r?`n" | Where-Object { $_ -match '已是运行中的实例' } | Select-Object -First 1))

# 干净退出
[MfWin]::CloseAll([uint32]$p1.Id) | Out-Null
Start-Sleep -Seconds 3
Check '首实例干净退出' ($p1.HasExited) '已退出'
# ⚠ B1 复检新增（2026-10-12）：**必须检查退出码**。
#   此前只查 "HasExited"，于是进程以 0xC0000409（std::terminate/abort）崩溃退出时
#   也被判为通过 —— 实测：管道服务线程从未被 join，其静态析构直接 terminate。
#   这正是 known-issues 里 KI-002 的同族缺陷（"夹具只问做没做，不问做对没有"）。
if ($p1.HasExited) {
  $code = $p1.ExitCode
  Check '首实例退出码为 0' ($code -eq 0) ("exit=$code (0x{0:X8})" -f $code)
} else {
  Check '首实例退出码为 0' $false '进程未退出，无法取退出码'
}
Check '无进程残留' (@(Get-Process MacFolder -ErrorAction SilentlyContinue).Count -eq 0) "残留=$(@(Get-Process MacFolder -ErrorAction SilentlyContinue).Count)"

# 位置往返
Check '配置文件已生成' (Test-Path -LiteralPath $cfg) $cfg
if (Test-Path -LiteralPath $cfg) {
  $raw = [IO.File]::ReadAllText($cfg)
  Write-Output '--- 落盘内容 ---'
  Write-Output $raw
  Write-Output '--- 结束 ---'
  $j = $raw | ConvertFrom-Json
  $pos = $j.folder.positions.'\\.\DISPLAY1'
  if ($null -eq $pos) {
    # 键名转义差异时退化为取第一个
    $names = $j.folder.positions.PSObject.Properties.Name
    $pos = $j.folder.positions.$($names[0])
  }
  Check 'schema=2' ($j.schema -eq 2) ("schema=" + $j.schema)
  Check 'lastMonitor 已写入' (-not [string]::IsNullOrWhiteSpace($j.folder.lastMonitor)) ($j.folder.lastMonitor)

  # ⚠ 不要拿"自检设的坐标"当期望值：自检进程是 **DPI-unaware** 的，
  #   而挂件是 PerMonitorV2（本机 120 DPI）。同一个 SetWindowPos 在两侧看到的坐标差 1.25 倍
  #   （自检说 333,277，挂件实际落在 416,346）——这是坐标虚拟化，不是缺陷。
  #   要验的性质是"位置能跨重启保持"，所以改成**往返验证**：重启后挂件应回到存档位置。
  Check '位置非默认值（确实被记录）' (($pos.x -ne 200) -and ($pos.y -ne 200)) `
    ("存档=(" + $pos.x + "," + $pos.y + ") 默认=(200,200)")

  Write-Output ''
  Write-Output '--- 往返验证（B4i 后的契约，见 known-issues KI-093）---'
  $o3 = Join-Path $env:TEMP ('mf-b1-self3-' + [guid]::NewGuid().ToString('N').Substring(0,6) + '.txt')
  $p3 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o3
  Start-Sleep -Seconds 3
  $w3 = [MfWin]::FindByClass([uint32]$p3.Id, 'MacFolder.FolderWidget')
  Check '重启后挂件存在' ($w3 -ne [IntPtr]::Zero) ("hwnd=" + $w3)
  $first = $null
  if ($w3 -ne [IntPtr]::Zero -and $movedTo) {
    $r3 = New-Object MfWin+RECT
    [MfWin]::GetWindowRect($w3, [ref]$r3) | Out-Null
    # ⚠ B4i（设计-v6 §3 ⑤ / A25 ⑤ / 决策 D-d）：存档位置**不在格点上**时，载入吸附是**一次性迁移**。
    #   本自检用 SetWindowPos 直接摆窗口（绕过产品拖动路径）⇒ 存档值天然不在格点上，
    #   因此"逐像素回到自检设的位置"这条旧断言已被 B4i **有意取代**（KI-093，用户选定方案①）。
    #   新判据分两层，且都更硬：
    #     ① 首次重启 = 最近格点吸附：迁移幅度必须 ≤ 一个格步长（物理 95×128 @120dpi，
    #        虚拟化后 ≈76×103；取 130 留余量）—— 排除"位置被乱放/丢失"；
    #     ② **二次重启起逐像素保持**（吸附幂等 ⇒ 固定点）—— 这才是"持久化没坏"的硬判据，
    #        与旧的逐像素判据同样严格。
    $migX = [Math]::Abs($r3.Left - $movedTo[0])
    $migY = [Math]::Abs($r3.Top - $movedTo[1])
    Check '首次重启：迁移幅度 ≤ 一个格步长（最近格点吸附，非乱放）' (($migX -le 130) -and ($migY -le 130)) `
      ("自检设=(" + $movedTo[0] + "," + $movedTo[1] + ") 重启后=(" + $r3.Left + "," + $r3.Top + ") 位移=(" + $migX + "," + $migY + ")")
    $first = @($r3.Left, $r3.Top)
  }
  [MfWin]::CloseAll([uint32]$p3.Id) | Out-Null
  Start-Sleep -Seconds 2
  Remove-Item -LiteralPath $o3 -Force -ErrorAction SilentlyContinue

  # 二次重启：吸附幂等 ⇒ 位置必须**逐像素**保持（持久化链路的硬判据，不因 B4i 放宽）
  if ($null -ne $first) {
    $o4 = Join-Path $env:TEMP ('mf-b1-self4-' + [guid]::NewGuid().ToString('N').Substring(0,6) + '.txt')
    $p4 = Start-Process -FilePath $exe -PassThru -RedirectStandardOutput $o4
    Start-Sleep -Seconds 3
    $w4 = [MfWin]::FindByClass([uint32]$p4.Id, 'MacFolder.FolderWidget')
    Check '二次重启挂件存在' ($w4 -ne [IntPtr]::Zero) ("hwnd=" + $w4)
    if ($w4 -ne [IntPtr]::Zero) {
      $r4 = New-Object MfWin+RECT
      [MfWin]::GetWindowRect($w4, [ref]$r4) | Out-Null
      # 自检与挂件都在同一 DPI 虚拟化下读，故两侧可比（±2px 容差沿用原断言口径）
      $okX = [Math]::Abs($r4.Left - $first[0]) -le 2
      $okY = [Math]::Abs($r4.Top - $first[1]) -le 2
      Check '位置跨重启保持（吸附幂等后逐像素）' ($okX -and $okY) `
        ("第一次重启=(" + $first[0] + "," + $first[1] + ") 第二次重启=(" + $r4.Left + "," + $r4.Top + ")")
    }
    [MfWin]::CloseAll([uint32]$p4.Id) | Out-Null
    Start-Sleep -Seconds 2
    Remove-Item -LiteralPath $o4 -Force -ErrorAction SilentlyContinue
  }
}
Remove-Item -LiteralPath $o1, $o2 -Force -ErrorAction SilentlyContinue

Write-Output ''
if ($bad -gt 0) { Write-Output ("自检失败项: $bad"); exit 2 }
Write-Output 'B1 自检全部通过。'
