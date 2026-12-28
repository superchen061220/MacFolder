# MacFolder · 安装（可选，B8）
#
# 解压版直接双击 exe 就能用；这个脚本只解决"想放开始菜单、想在固定目录"的人：
#   1) 复制到 %LOCALAPPDATA%\Programs\MacFolder（用户目录，**不需要管理员**）
#   2) 建开始菜单快捷方式
#   3) 启动
#
# 不写开机自启：自启的唯一入口是产品自己的设置面板（B6b），
#   否则会与"配置里的 autostart=false"打架（下次启动会被 ApplyAutostart 抹掉）。
#
# 用法：powershell -ExecutionPolicy Bypass -File install.ps1 [-TargetDir D:\Apps\MacFolder] [-NoLaunch] [-NoShortcut]

param(
    [string]$TargetDir = "",
    [switch]$NoLaunch,
    [switch]$NoShortcut
)

$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
if (-not $TargetDir) { $TargetDir = Join-Path $env:LOCALAPPDATA 'Programs\MacFolder' }

$exeSrc = Join-Path $src 'MacFolder.exe'
if (-not (Test-Path -LiteralPath $exeSrc)) { throw "找不到 $exeSrc（请把脚本放在解压目录里运行）" }

$TargetDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($TargetDir)
$targetExe = Join-Path $TargetDir 'MacFolder.exe'
if ($targetExe -eq $exeSrc) { throw '请将安装目录与解压目录分开。' }
# 只通知安装目标，避免关闭其他目录的实例。
$proc = @(Get-Process -Name MacFolder -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -eq $targetExe })
if ($proc.Count -gt 0) {
    if (-not ('MacFolderInstallPipe' -as [type])) {
        Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
public static class MacFolderInstallPipe {
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool GetNamedPipeServerProcessId(
        Microsoft.Win32.SafeHandles.SafePipeHandle handle, out uint id);
}
'@
    }
    $pipe = $null
    Write-Output '检测到正在运行的实例，先发送退出指令…'
    try {
        $pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'MacFolder.SingleInstance', 'InOut')
        $pipe.Connect(1500)
        [uint32]$ownerId = 0
        if (-not [MacFolderInstallPipe]::GetNamedPipeServerProcessId($pipe.SafePipeHandle, [ref]$ownerId) -or
            $ownerId -notin $proc.Id) { throw '未能确认管道属于安装目标。' }
        $bytes = [Text.Encoding]::Unicode.GetBytes('quit')
        $pipe.Write($bytes, 0, $bytes.Length)
        $pipe.Flush()
    } catch { throw "无法通知 MacFolder 退出，已停止安装。$_" }
    finally { if ($pipe) { $pipe.Dispose() } }
    $deadline = [Diagnostics.Stopwatch]::StartNew()
    foreach ($instance in $proc) {
        if (-not $instance.WaitForExit([Math]::Max(0, 5000 - [int]$deadline.ElapsedMilliseconds))) {
            throw 'MacFolder 未在 5 秒内退出，已停止安装。'
        }
    }
}

New-Item -ItemType Directory -Path $TargetDir -Force | Out-Null
# 同卷暂存、校验后再替换，复制失败不会截断原 exe。
$stage = Join-Path $TargetDir ('.mf-' + [guid]::NewGuid().ToString('N') + '.tmp')
try {
    [IO.File]::Copy($exeSrc, $stage, $false)
    if ((Get-FileHash -LiteralPath $stage).Hash -ne (Get-FileHash -LiteralPath $exeSrc).Hash) {
        throw '安装文件校验失败。'
    }
    if ([IO.File]::Exists($targetExe)) {
        $previous = $targetExe + '.previous'
        [IO.File]::Replace($stage, $targetExe, $previous)
        Write-Output "上一版程序已保存到 $previous"
    } else {
        [IO.File]::Move($stage, $targetExe)
    }
} finally {
    if ([IO.File]::Exists($stage)) { [IO.File]::Delete($stage) }
}
foreach ($f in @('LICENSE', 'README.md', 'uninstall.ps1')) {
    $p = Join-Path $src $f
    if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination $TargetDir -Force }
}
Write-Output "已安装到：$TargetDir"

if (-not $NoShortcut) {
    $lnkDir = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
    $lnk = Join-Path $lnkDir 'MacFolder.lnk'
    $shell = New-Object -ComObject WScript.Shell
    $s = $shell.CreateShortcut($lnk)
    $s.TargetPath = Join-Path $TargetDir 'MacFolder.exe'
    $s.WorkingDirectory = $TargetDir
    $s.IconLocation = (Join-Path $TargetDir 'MacFolder.exe') + ',0'
    $s.Description = 'MacFolder —— Windows 桌面「程序文件夹」'
    $s.Save()
    Write-Output "已创建开始菜单快捷方式：$lnk"
}

if (-not $NoLaunch) {
    Start-Process -FilePath (Join-Path $TargetDir 'MacFolder.exe') -WorkingDirectory $TargetDir
    Write-Output '已启动'
}
