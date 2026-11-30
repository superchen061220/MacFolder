# MacFolder · 打包（B8）
#
# 产出：dist\MacFolder-<版本>-win64\ 与同名 .zip
#   ├─ MacFolder.exe        产品本体（图标/清单/VERSIONINFO 都嵌在 exe 里）
#   ├─ install.ps1          可选安装（复制到 %LOCALAPPDATA%\Programs，建开始菜单快捷方式）
#   ├─ uninstall.ps1        卸载（停进程 → 删自启 → 删程序；数据默认保留，-RemoveData 才删）
#   ├─ README.md / LICENSE
#   └─ SHA256SUMS.txt
#
# 纪律：
#   · 版本号**只从 exe 的 VERSIONINFO 读**（assets/MacFolder.rc 是唯一真源），不在这里再写一遍
#   · 源码比 exe 新就拒绝打包（与门禁的"二进制新鲜度闸门"同一条规矩）
#   · 不打包用户数据、不打包 build/ 中间产物
#
# 用法：powershell -ExecutionPolicy Bypass -File tools\package.ps1 [-OutDir dist]

param(
    [string]$OutDir = ""
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $OutDir) { $OutDir = Join-Path $root 'dist' }

$exe = Join-Path $root 'build\bin\MacFolder.exe'
if (-not (Test-Path -LiteralPath $exe)) {
    throw "找不到 $exe —— 先跑 tools\build-b1.cmd Release"
}
$exeItem = Get-Item -LiteralPath $exe
$stale = @(Get-ChildItem -LiteralPath (Join-Path $root 'src') -Recurse -File |
           Where-Object { $_.LastWriteTime -gt $exeItem.LastWriteTime })
if ($stale.Count -gt 0) {
    throw ("二进制过期：{0} 个源文件比 exe 新（最新：{1}）。先重新构建再打包。" -f `
           $stale.Count, $stale[0].FullName)
}

$ver = $exeItem.VersionInfo.FileVersion
if (-not $ver) { $ver = '0.0.0.0' }
$tag = "MacFolder-$ver-win64"
$stage = Join-Path $OutDir $tag

if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

Copy-Item -LiteralPath $exe -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'tools\install.ps1') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'tools\uninstall.ps1') -Destination $stage

$hash = (Get-FileHash -LiteralPath (Join-Path $stage 'MacFolder.exe') -Algorithm SHA256).Hash
Set-Content -LiteralPath (Join-Path $stage 'SHA256SUMS.txt') -Value ($hash + '  MacFolder.exe') -Encoding ASCII

$notes = @"
MacFolder $ver（win64）

快速使用：双击 MacFolder.exe 即可，无需安装。
  · 配置与数据：%APPDATA%\MacFolder（folders.json / 图标缓存 / owned 副本）
  · 崩溃转储：%LOCALAPPDATA%\MacFolder\crash（保留最近 3 份）
  · 卸载：powershell -ExecutionPolicy Bypass -File uninstall.ps1
          加 -RemoveData 才会删除配置与文件夹内容（默认保留）
  · 安装到本机（可选）：powershell -ExecutionPolicy Bypass -File install.ps1

SHA256(MacFolder.exe) = $hash
"@
Set-Content -LiteralPath (Join-Path $stage 'README-安装说明.txt') -Value $notes -Encoding UTF8

$zip = Join-Path $OutDir ($tag + '.zip')
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal

$zipSize = [math]::Round((Get-Item -LiteralPath $zip).Length / 1KB, 0)
Write-Output ("打包完成：{0}" -f $zip)
Write-Output ("  版本 {0} · exe {1} KB · zip {2} KB" -f $ver, [math]::Round($exeItem.Length/1KB,0), $zipSize)
Write-Output ("  SHA256 = {0}" -f $hash)
