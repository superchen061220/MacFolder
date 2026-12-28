# 只列候选，不移动、删除或执行文件。退出 MacFolder 后核对，避免混入仍可撤销的备份。
[CmdletBinding()]
param([string]$Root = (Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'MacFolder'))
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Root -PathType Container)) { return }
foreach ($folder in Get-ChildItem -LiteralPath $Root -Directory -Filter 'owned-*' -Force) {
    if ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
    foreach ($file in Get-ChildItem -LiteralPath $folder.FullName -File -Force) {
        if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        if ($file.Name -cnotmatch '^\.(.+)\.b5bak-([0-9]+)-([0-9]+)$') { continue }
        $original = Join-Path $folder.FullName $Matches[1]
        [pscustomobject]@{
            Backup = $file.FullName
            Original = $original
            OriginalExists = Test-Path -LiteralPath $original
            Bytes = $file.Length
            LastWriteTime = $file.LastWriteTime
        }
    }
}
