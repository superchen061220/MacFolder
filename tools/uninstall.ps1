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

# ---- 1) 停进程：先发管道 quit（UTF-16LE，产品按 wchar_t 读），等 5s，超时才强杀 ----
$proc = @(Get-Process -Name 'MacFolder' -ErrorAction SilentlyContinue)
if ($proc.Count -gt 0) {
    Say "停止运行中的实例（$($proc.Count) 个）…"
    try {
        $pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'MacFolder.SingleInstance', 'InOut')
        $pipe.Connect(1500)
        $bytes = [Text.Encoding]::Unicode.GetBytes('quit')
        $pipe.Write($bytes, 0, $bytes.Length)
        $pipe.Flush()
        $pipe.Dispose()
    } catch {
        Say "  管道不可用（$($_.Exception.Message)）—— 直接结束进程"
    }
    $deadline = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $deadline) {
        if (-not (Get-Process -Name 'MacFolder' -ErrorAction SilentlyContinue)) { break }
        Start-Sleep -Milliseconds 200
    }
    Get-Process -Name 'MacFolder' -ErrorAction SilentlyContinue |
        Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 400
}
Say '进程已停止'

# ---- 2) 自启 ----
foreach ($v in @('MacFolder', 'MacFolder.Selftest')) {
    try {
        $cur = Get-ItemProperty -Path $runKey -Name $v -ErrorAction SilentlyContinue
        if ($null -ne $cur) {
            Remove-ItemProperty -Path $runKey -Name $v -Force
            Say "已删除自启项：$v"
        }
    } catch {
        Say "自启项 $v 处理失败（可忽略）：$($_.Exception.Message)"
    }
}

# ---- 3) 程序目录：只认"里面有 MacFolder.exe"的目录，避免误删 ----
if (Test-Path -LiteralPath $TargetDir) {
    $exePath = Join-Path $TargetDir 'MacFolder.exe'
    if (-not (Test-Path -LiteralPath $exePath)) {
        Say "!! $TargetDir 里没有 MacFolder.exe —— 已跳过删除（请手工确认路径）"
    } else {
        foreach ($f in [IO.Directory]::GetFiles($TargetDir)) {
            if ([IO.Path]::GetFileName($f) -ne 'uninstall.ps1') {
                try { [IO.File]::Delete($f); Say "  删除 $f" } catch { Say "  跳过 $f（$($_.Exception.Message)）" }
            }
        }
        foreach ($d in [IO.Directory]::GetDirectories($TargetDir)) {
            try { [IO.Directory]::Delete($d, $true); Say "  删除目录 $d" } catch { Say "  跳过 $d（$($_.Exception.Message)）" }
        }
        Say "已清空程序目录：$TargetDir"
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

# ---- 5) 自删脚本 + 空目录 ----
$self = $MyInvocation.MyCommand.Path
try {
    if ($self -and (Test-Path -LiteralPath $self)) { [IO.File]::Delete($self) }
    $left = @([IO.Directory]::GetFileSystemEntries($TargetDir))
    if ($left.Count -eq 0) { [IO.Directory]::Delete($TargetDir) }
    Say '卸载完成'
} catch {
    Say "脚本自删失败（请手动删 $TargetDir）：$($_.Exception.Message)"
}
