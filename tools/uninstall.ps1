# MacFolder · 卸载（B8）
#
# 做四件事（顺序固定）：
#   1) 让正在跑的挂件**优雅退出**（命名管道 quit；超时才 Stop-Process）
#   2) 删开机自启（HKCU\...\Run 的 MacFolder 值）
#   3) 删程序目录（只删含 MacFolder.exe 的目录；脚本自己最后删）
#   4) 数据默认**保留**：%APPDATA%\MacFolder（配置/图标缓存/owned 文件夹内容）
#      加 -RemoveData 才连数据一起删 —— 这一步不可逆，所以必须显式给。
#
# ⚠ 删除一律走 .NET（[IO.File]/[IO.Directory]），不用 Remove-Item 管道：
#   ① 更精确（每个路径都显式给，不依赖通配/管道语义）；② 部分受限环境会拦截 Remove-Item。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File uninstall.ps1                 # 只卸程序
#   powershell -ExecutionPolicy Bypass -File uninstall.ps1 -RemoveData     # 连数据一起删
#   powershell -ExecutionPolicy Bypass -File uninstall.ps1 -TargetDir D:\X # 非默认安装位置
#   -Yes 跳过确认（自动化用）

param(
    [string]$TargetDir = "",
    [switch]$RemoveData,
    [switch]$Yes
)

$ErrorActionPreference = 'Stop'
if (-not $TargetDir) { $TargetDir = Join-Path $env:LOCALAPPDATA 'Programs\MacFolder' }
$TargetDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($TargetDir)
$targetExe = Join-Path $TargetDir 'MacFolder.exe'
$targetExeNorm = [IO.Path]::GetFullPath($targetExe)

$dataDir  = Join-Path $env:APPDATA 'MacFolder'
$localDir = Join-Path $env:LOCALAPPDATA 'MacFolder'
$runKey   = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'

function Say($s) { Write-Output $s }

if (-not $Yes) {
    Say "将要卸载：$TargetDir"
    if ($RemoveData) { Say "数据目录：$dataDir（**会被删除**）" } else { Say "数据目录：$dataDir（保留）" }
    $ans = Read-Host '继续？(y/N)'
    if ($ans -ne 'y' -and $ans -ne 'Y') { Say '已取消'; exit 1 }
}

# ---- 1) 停进程：仅针对当前安装目录的 MacFolder.exe（核对路径与管道 PID，不误杀他处实例）----
$proc = @(Get-Process -Name 'MacFolder' -ErrorAction SilentlyContinue |
    Where-Object {
        try { $_.Path -and ([IO.Path]::GetFullPath($_.Path) -ieq $targetExeNorm) }
        catch { $false }
    })
if ($proc.Count -gt 0) {
    Say "停止目标目录运行中的实例（$($proc.Count) 个）…"
    if (-not ('MacFolderUninstallPipe' -as [type])) {
        Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
public static class MacFolderUninstallPipe {
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool GetNamedPipeServerProcessId(
        Microsoft.Win32.SafeHandles.SafePipeHandle handle, out uint id);
}
'@
    }
    $pipe = $null
    try {
        $pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'MacFolder.SingleInstance', 'InOut')
        $pipe.Connect(1500)
        [uint32]$ownerId = 0
        if ([MacFolderUninstallPipe]::GetNamedPipeServerProcessId($pipe.SafePipeHandle, [ref]$ownerId) -and
            ($ownerId -in $proc.Id)) {
            $bytes = [Text.Encoding]::Unicode.GetBytes('quit')
            $pipe.Write($bytes, 0, $bytes.Length)
            $pipe.Flush()
        } else {
            Say '  管道不属于当前卸载目录，跳过管道退出并直接结束目标实例'
        }
    } catch {
        Say "  管道不可用（$($_.Exception.Message)）—— 直接结束目标进程"
    } finally {
        if ($pipe) { $pipe.Dispose() }
    }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    foreach ($instance in $proc) {
        $remain = [Math]::Max(0, 5000 - [int]$sw.ElapsedMilliseconds)
        try { [void]$instance.WaitForExit($remain) } catch {}
    }
    foreach ($instance in $proc) {
        try {
            if (-not $instance.HasExited) {
                Stop-Process -Id $instance.Id -Force -ErrorAction SilentlyContinue
            }
        } catch {}
    }
    Start-Sleep -Milliseconds 400
}
Say '目标进程已停止'

# ---- 2) 自启（仅清理指向当前安装目标的自启项，避免触碰其他目录或真实环境自检项）----
foreach ($v in @('MacFolder', 'MacFolder.Selftest')) {
    try {
        $cur = Get-ItemProperty -Path $runKey -Name $v -ErrorAction SilentlyContinue
        if ($null -ne $cur) {
            $val = [string]$cur.$v
            $shouldDelete = $false
            $trimmed = $val.Trim()
            if ($trimmed.StartsWith('"')) {
                $endQ = $trimmed.IndexOf('"', 1)
                if ($endQ -gt 1) { $trimmed = $trimmed.Substring(1, $endQ - 1) }
            }
            try {
                if ($trimmed -and ([IO.Path]::GetFullPath($trimmed) -ieq $targetExeNorm)) {
                    $shouldDelete = $true
                }
            } catch {}
            if ($shouldDelete) {
                Remove-ItemProperty -Path $runKey -Name $v -Force
                Say "已删除自启项：$v"
            } else {
                Say "保留指向其他目录的自启项：$v"
            }
        }
    } catch {
        Say "自启项 $v 处理失败（可忽略）：$($_.Exception.Message)"
    }
}

# ---- 2b) 开始菜单快捷方式（仅当指向当前安装目标时删除）----
try {
    $lnk = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\MacFolder.lnk'
    if (Test-Path -LiteralPath $lnk) {
        $shell = New-Object -ComObject WScript.Shell
        $sc = $shell.CreateShortcut($lnk)
        if ($sc.TargetPath -and ([IO.Path]::GetFullPath($sc.TargetPath) -ieq $targetExeNorm)) {
            [IO.File]::Delete($lnk)
            Say "已删除开始菜单快捷方式：$lnk"
        }
    }
} catch {
    Say "开始菜单快捷方式处理失败（可忽略）：$($_.Exception.Message)"
}

# ---- 3) 程序目录：仅在存在真实文件 MacFolder.exe 时按清单删除自身文件，绝不误删用户文件或子目录 ----
if (Test-Path -LiteralPath $TargetDir -PathType Container) {
    if (-not (Test-Path -LiteralPath $targetExe -PathType Leaf)) {
        Say "!! $TargetDir 里没有 MacFolder.exe 文件 —— 已跳过删除（请手工确认路径）"
    } else {
        $ownedFiles = @('MacFolder.exe', 'MacFolder.exe.previous', 'LICENSE', 'README.md')
        foreach ($name in $ownedFiles) {
            $f = Join-Path $TargetDir $name
            if ([IO.File]::Exists($f)) {
                try { [IO.File]::Delete($f); Say "  删除 $f" } catch { Say "  跳过 $f（$($_.Exception.Message)）" }
            }
        }
        Say "已清理 MacFolder 程序文件：$TargetDir"
    }
} else {
    Say "程序目录不存在，跳过：$TargetDir"
}

# ---- 4) 数据 ----
if ($RemoveData) {
    foreach ($d in @($dataDir, $localDir)) {
        if (Test-Path -LiteralPath $d) {
            try {
                [IO.Directory]::Delete($d, $true)
                Say "已删除数据：$d"
            } catch {
                Say "删除失败（可能有进程占用）：$d —— $($_.Exception.Message)"
            }
        }
    }
} else {
    Say "数据保留在：$dataDir（要删请重跑并加 -RemoveData）"
}

# ---- 5) 自删脚本 + 仅在目录已空时删除目录 ----
$self = $MyInvocation.MyCommand.Path
try {
    if ($self -and (Test-Path -LiteralPath $self)) {
        $selfDir = [IO.Path]::GetFullPath((Split-Path -Parent $self))
        $targetDirNorm = [IO.Path]::GetFullPath($TargetDir)
        if ($selfDir -ieq $targetDirNorm) { [IO.File]::Delete($self) }
    }
    if ([IO.Directory]::Exists($TargetDir)) {
        $left = @([IO.Directory]::GetFileSystemEntries($TargetDir))
        if ($left.Count -eq 0) { [IO.Directory]::Delete($TargetDir) }
        else { Say "目录仍包含其他用户文件，已保留目录：$TargetDir" }
    }
    Say '卸载完成'
} catch {
    Say "脚本自删失败（请手动删 $TargetDir）：$($_.Exception.Message)"
}
