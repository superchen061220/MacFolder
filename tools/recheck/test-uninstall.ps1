#requires -Version 7.0
# Batch 14（B14-01 / B14-02）卸载安全自检脚本：
#   1) B14-01：自定义安装目录含无关用户文件与嵌套目录时，卸载仅删 MacFolder 清单文件，
#      用户文件与哈希原样保留、非空目录不被删除；
#   2) B14-01：纯 MacFolder 目录卸载后清空并删除目录本身；
#   3) B14-02：目录 B 有运行中的 MacFolder 实例时，卸载目录 A 不得关闭或强杀目录 B 的实例。
# 退出码：0 = 全过；2 = 有失败。

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$uninstallSrc = Join-Path $root 'tools\uninstall.ps1'
$slimExe = Join-Path $root 'build-slim\bin\MacFolder.exe'
if (-not (Test-Path -LiteralPath $slimExe)) {
  $slimExe = Join-Path $root 'build\bin\MacFolder.exe'
}
if (-not (Test-Path -LiteralPath $uninstallSrc) -or -not (Test-Path -LiteralPath $slimExe)) {
  Write-Output 'FAIL 缺少 uninstall.ps1 或 MacFolder.exe'
  exit 2
}

$sandbox = Join-Path $env:TEMP ('mf-b14-uninstall-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $sandbox -Force | Out-Null

$checks = 0
$fails = 0
function Assert-Check([string]$name, [bool]$ok, [string]$detail = '') {
  $script:checks++
  if ($ok) {
    Write-Output "OK   $name"
  } else {
    $script:fails++
    Write-Output "FAIL $name  $detail"
  }
}

$procB = $null
try {
  # ---- 1) B14-01：保留用户无关文件与子目录 ----
  $dirShared = Join-Path $sandbox 'shared-install'
  $subDir = Join-Path $dirShared 'my-docs\nested'
  New-Item -ItemType Directory -Path $subDir -Force | Out-Null
  foreach ($f in @('MacFolder.exe', 'MacFolder.exe.previous', 'LICENSE', 'README.md')) {
    [IO.File]::WriteAllText((Join-Path $dirShared $f), "mf-$f")
  }
  Copy-Item -LiteralPath $uninstallSrc -Destination (Join-Path $dirShared 'uninstall.ps1') -Force
  $userTop = Join-Path $dirShared 'user-notes.txt'
  $userNested = Join-Path $subDir 'secret.txt'
  [IO.File]::WriteAllText($userTop, 'keep-top-file-content')
  [IO.File]::WriteAllText($userNested, 'keep-nested-file-content')
  $hTopBefore = (Get-FileHash -LiteralPath $userTop -Algorithm SHA256).Hash
  $hNestedBefore = (Get-FileHash -LiteralPath $userNested -Algorithm SHA256).Hash

  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $dirShared 'uninstall.ps1') -TargetDir $dirShared -Yes | Out-Null
  $mfRemoved = (-not (Test-Path -LiteralPath (Join-Path $dirShared 'MacFolder.exe'))) -and
               (-not (Test-Path -LiteralPath (Join-Path $dirShared 'MacFolder.exe.previous'))) -and
               (-not (Test-Path -LiteralPath (Join-Path $dirShared 'LICENSE'))) -and
               (-not (Test-Path -LiteralPath (Join-Path $dirShared 'README.md'))) -and
               (-not (Test-Path -LiteralPath (Join-Path $dirShared 'uninstall.ps1')))
  $userPreserved = (Test-Path -LiteralPath $userTop) -and (Test-Path -LiteralPath $userNested) -and
                   ((Get-FileHash -LiteralPath $userTop -Algorithm SHA256).Hash -eq $hTopBefore) -and
                   ((Get-FileHash -LiteralPath $userNested -Algorithm SHA256).Hash -eq $hNestedBefore)
  Assert-Check 'B14-01 卸载仅删除 MacFolder 清单文件并完整保留无关用户文件与子目录' ($mfRemoved -and $userPreserved) `
               "mfRemoved=$mfRemoved userPreserved=$userPreserved"

  # ---- 2) B14-01：纯安装目录卸载后自动删除空目录 ----
  $dirClean = Join-Path $sandbox 'clean-install'
  New-Item -ItemType Directory -Path $dirClean -Force | Out-Null
  foreach ($f in @('MacFolder.exe', 'LICENSE', 'README.md')) {
    [IO.File]::WriteAllText((Join-Path $dirClean $f), "mf-$f")
  }
  Copy-Item -LiteralPath $uninstallSrc -Destination (Join-Path $dirClean 'uninstall.ps1') -Force
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $dirClean 'uninstall.ps1') -TargetDir $dirClean -Yes | Out-Null
  Assert-Check 'B14-01 纯安装目录卸载后清空并删除空目录' (-not (Test-Path -LiteralPath $dirClean))

  # ---- 2b) B14-01：若 MacFolder.exe 是同名目录而非文件，跳过删除且保留同目录 LICENSE/README ----
  $dirFakeExe = Join-Path $sandbox 'fake-exe-dir'
  New-Item -ItemType Directory -Path (Join-Path $dirFakeExe 'MacFolder.exe') -Force | Out-Null
  [IO.File]::WriteAllText((Join-Path $dirFakeExe 'LICENSE'), 'user-license')
  [IO.File]::WriteAllText((Join-Path $dirFakeExe 'README.md'), 'user-readme')
  & powershell -NoProfile -ExecutionPolicy Bypass -File $uninstallSrc -TargetDir $dirFakeExe -Yes | Out-Null
  $fakeSafe = (Test-Path -LiteralPath (Join-Path $dirFakeExe 'MacFolder.exe') -PathType Container) -and
              (Test-Path -LiteralPath (Join-Path $dirFakeExe 'LICENSE') -PathType Leaf) -and
              (Test-Path -LiteralPath (Join-Path $dirFakeExe 'README.md') -PathType Leaf)
  Assert-Check 'B14-01 MacFolder.exe 为同名目录时拒绝卸载并保留用户 LICENSE/README' $fakeSafe

  # ---- 3) B14-02：卸载目录 A 不误杀目录 B 运行中的实例；卸载目录 B 能经管道优雅停止目录 B ----
  $dirA = Join-Path $sandbox 'inst-A'
  $dirB = Join-Path $sandbox 'inst-B'
  $cfgB = Join-Path $sandbox 'cfg-B\folders.json'
  New-Item -ItemType Directory -Path $dirA, $dirB, (Split-Path -Parent $cfgB) -Force | Out-Null
  Copy-Item -LiteralPath $slimExe -Destination (Join-Path $dirA 'MacFolder.exe') -Force
  Copy-Item -LiteralPath $uninstallSrc -Destination (Join-Path $dirA 'uninstall.ps1') -Force
  Copy-Item -LiteralPath $slimExe -Destination (Join-Path $dirB 'MacFolder.exe') -Force
  Copy-Item -LiteralPath $uninstallSrc -Destination (Join-Path $dirB 'uninstall.ps1') -Force

  $procB = Start-Process -FilePath (Join-Path $dirB 'MacFolder.exe') -ArgumentList @("--config=`"$cfgB`"") -PassThru
  Start-Sleep -Milliseconds 1200
  $aliveBefore = -not $procB.HasExited
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $dirA 'uninstall.ps1') -TargetDir $dirA -Yes | Out-Null
  Start-Sleep -Milliseconds 500
  $procB.Refresh()
  $aliveAfter = -not $procB.HasExited
  Assert-Check 'B14-02 卸载目录 A 时不关闭或强杀目录 B 的运行实例' `
               ($aliveBefore -and $aliveAfter -and (-not (Test-Path -LiteralPath $dirA))) `
               "aliveBefore=$aliveBefore aliveAfter=$aliveAfter dirAExists=$(Test-Path -LiteralPath $dirA)"

  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $dirB 'uninstall.ps1') -TargetDir $dirB -Yes | Out-Null
  $procB.Refresh()
  Assert-Check 'B14-02 卸载目标目录 B 时经管道停止目标实例并清理目录' `
               ($procB.HasExited -and (-not (Test-Path -LiteralPath $dirB))) `
               "exited=$($procB.HasExited) dirBExists=$(Test-Path -LiteralPath $dirB)"
} finally {
  if ($procB -and -not $procB.HasExited) {
    try { Stop-Process -Id $procB.Id -Force -ErrorAction SilentlyContinue } catch {}
    try { [void]$procB.WaitForExit(3000) } catch {}
  }
  Remove-Item -LiteralPath $sandbox -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Output "SUMMARY checks=$checks fail=$fails"
if ($fails -gt 0) { exit 2 }
exit 0
