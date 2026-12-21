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
#   · **只打瘦身版**（2026-11-30，KI-272 收尾）：默认取 build-slim\（MF_WITH_PROBES=OFF），
#     且打包前实跑一次 --test-crashdump 验证探针确实被拒绝（exit=2）。探针版 1627KB 会把
#     --test-crash（会杀进程）等全套入口交给用户；瘦身版 718KB。确需打包探针版走 -AllowProbes。
#
# 用法：
#   tools\build-b1.cmd slim                       # 先产出 build-slim\bin\MacFolder.exe
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1 [-OutDir dist] [-BuildDir build-slim] [-AllowProbes]

param(
    [string]$OutDir = "",
    [string]$BuildDir = "",
    [switch]$AllowProbes
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $OutDir) { $OutDir = Join-Path $root 'dist' }
if (-not $BuildDir) { $BuildDir = 'build-slim' }

$exe = Join-Path $root (Join-Path $BuildDir 'bin\MacFolder.exe')
if (-not (Test-Path -LiteralPath $exe)) {
    throw ("找不到 {0} —— 先跑 tools\build-b1.cmd slim（发布用瘦身构建）" -f $exe)
}
$exeItem = Get-Item -LiteralPath $exe
$stale = @(Get-ChildItem -LiteralPath (Join-Path $root 'src') -Recurse -File |
           Where-Object { $_.LastWriteTime -gt $exeItem.LastWriteTime })
if ($stale.Count -gt 0) {
    throw ("二进制过期：{0} 个源文件比 exe 新（最新：{1}）。先重新构建再打包。" -f `
           $stale.Count, $stale[0].FullName)
}

# ---- 探针闸门（2026-11-30；2026-12-02 KI-300 修假绿）--------------------------
#   判据看行为，不看体积/文件名：用 --test-crashdump 起一次（写出临时目录后立即退）。
#     · 瘦身版（NoProbeDispatch）：识别到 --test-* 直接 exit=2，**不写任何文件**；
#     · 探针版：`RunTestCrashDump` 正常 → exit=0；但**断言失败也 return 2**
#       （ProbeCrash.cpp:92-94、:133），且会写出 crashdump-report.txt / .dmp。
#   ⚠ 只判 exit=2 是假绿：探针版跑门禁失败时同样返回 2 ⇒ 会把带 --test-crash 的
#     调试版当成"无探针"发布（KI-300）。⇒ 双判据：exit=2 **且** 临时目录里没有产物。
#   比扫字符串可靠（探针名可能被改），也比"看体积"确定。
if (-not $AllowProbes) {
    $gateDir = Join-Path $env:TEMP ('mf-pkg-gate-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $gateDir -Force | Out-Null
    $rc = $null
    $gateArtifacts = -1
    try {
        # 参数值必须加引号：$env:TEMP 可能含空格，Start-Process -ArgumentList 传单字符串
        #   时不会自动加引号 ⇒ 路径被拆成两段（CmdLine 只拿到前半截）。
        $p = Start-Process -FilePath $exe -ArgumentList ('--test-crashdump="' + $gateDir + '"') `
                           -PassThru -WindowStyle Hidden
        if (-not $p.WaitForExit(30000)) {
            $p.Kill()
            throw "探针闸门超时：exe 未在 30s 内退出（疑似落进主程序）"
        }
        $rc = $p.ExitCode
        $gateArtifacts = @(Get-ChildItem -LiteralPath $gateDir -Recurse -File `
                                         -ErrorAction SilentlyContinue).Count
    } finally {
        Remove-Item -LiteralPath $gateDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    if ($rc -ne 2) {
        throw ("发布包含探针：对 --test-* 返回 exit={0}（应为 2）。`n" -f $rc) +
              "  发布版请用 tools\build-b1.cmd slim 构建（MF_WITH_PROBES=OFF）；`n" +
              "  确需打包探针版，显式加 -AllowProbes。"
    }
    if ($gateArtifacts -ne 0) {
        throw ("发布包含探针：exit=2 但 --test-crashdump 写出了 {0} 个产物（应为 0）。`n" -f $gateArtifacts) +
              "  exit=2 不是瘦版专属：探针版断言失败也返回 2，只是会写 crashdump-report.txt / .dmp。`n" +
              "  请确认用的是 tools\build-b1.cmd slim（MF_WITH_PROBES=OFF）构建的 exe。"
    }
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
  · 本包为发布瘦身版：不含 --test-* / --probe-* 诊断入口（门禁请用源码默认构建）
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
Write-Output ("  版本 {0} · 来源 {1} · exe {2} KB · zip {3} KB" -f `
              $ver, $BuildDir, [math]::Round($exeItem.Length/1KB,0), $zipSize)
Write-Output ("  探针   {0}" -f $(if ($AllowProbes) { '含探针（-AllowProbes 显式放行）' } else { '无（已用 --test-* 行为验证 exit=2）' }))
Write-Output ("  SHA256 = {0}" -f $hash)
