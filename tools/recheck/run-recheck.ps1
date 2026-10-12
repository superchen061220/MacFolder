# B1 复检 · 独立运行器：构建 → 统计警告 → 跑四支探针 → 留存原始输出
# 全部产物落在 %TEMP%\mf-recheck\，不污染仓库（复检阶段不写 docs/evidence）
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$repo = 'C:\Users\19155\Desktop\MacFolder'
$out  = Join-Path $env:TEMP 'mf-recheck'
New-Item -ItemType Directory -Force -Path $out | Out-Null

# ---- ① 构建（独立 build 目录，不复用仓库 build\）----
$blog = Join-Path $out 'build.log'
$bcmd = Join-Path $out 'build-recheck.cmd'
# .cmd 必须 CRLF
$t = [IO.File]::ReadAllText($bcmd)
$t = $t -replace "`r`n", "`n" -replace "`n", "`r`n"
[IO.File]::WriteAllText($bcmd, $t, [Text.UTF8Encoding]::new($false))

& cmd.exe /c "`"$bcmd`" > `"$blog`" 2>&1"
$buildExit = $LASTEXITCODE
$btext = [IO.File]::ReadAllText($blog)

$warnLines = @($btext -split "`r?`n" | Where-Object { $_ -match 'warning [A-Z]+\d+' })
$errLines  = @($btext -split "`r?`n" | Where-Object { $_ -match 'error [A-Z]+\d+' })
Write-Output "=== ① 构建（独立目录 $out\build）==="
Write-Output ("构建退出码 = {0}" -f $buildExit)
Write-Output ("warning 行数 = {0}" -f $warnLines.Count)
$warnLines | Select-Object -First 20 | ForEach-Object { Write-Output ("  W| " + $_) }
Write-Output ("error 行数 = {0}" -f $errLines.Count)
$errLines | Select-Object -First 20 | ForEach-Object { Write-Output ("  E| " + $_) }
$exe = Join-Path $out 'build\bin\MacFolder.exe'
Write-Output ("产物存在 = {0}  ({1} bytes)" -f (Test-Path -LiteralPath $exe), (Get-Item -LiteralPath $exe -ErrorAction SilentlyContinue).Length)

if (-not (Test-Path -LiteralPath $exe)) { Write-Output '构建失败，后续探针跳过'; exit 3 }

# ---- ② 跑四支探针 + --help/--version，stdout 原始字节落盘（Log 重定向时写 UTF-16LE）----
function Run-Probe([string]$name, [string[]]$argv) {
  $o = Join-Path $out ("probe-$name.out.txt")
  $e = Join-Path $out ("probe-$name.err.txt")
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $repo -Wait -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  Write-Output ("--- {0}: exit={1} ---" -f $name, $p.ExitCode)
  if (Test-Path -LiteralPath $o) {
    $raw = [IO.File]::ReadAllBytes($o)
    # 判定编码：UTF-16LE 无 BOM（Log 写宽字符）→ 按 Unicode 读
    $txt = if ($raw.Length -ge 2 -and $raw[0] -eq 0x2D -and $raw[1] -eq 0x2D) {
      [Text.Encoding]::Unicode.GetString($raw)
    } elseif ($raw.Length -ge 2 -and $raw[0] -eq 0xFF -and $raw[1] -eq 0xFE) {
      [Text.Encoding]::Unicode.GetString($raw, 2, $raw.Length - 2)
    } else {
      [Text.Encoding]::UTF8.GetString($raw)
    }
    $txt = $txt.TrimEnd("`r", "`n", [char]0)
    # 只打印结论型行，避免刷屏
    $keep = @($txt -split "`r?`n" | Where-Object {
      $_ -match 'PROBE-|判定|结论|自反馈|段一|段二|位移图|方差|品红|format=|挂载|未判定|未测|A[1-6] |B[1-3] '
    })
    $keep | ForEach-Object { Write-Output ("  | " + $_) }
  }
  $eTxt = if (Test-Path -LiteralPath $e) { [IO.File]::ReadAllText($e) } else { '' }
  if ($eTxt.Trim()) { Write-Output ("  [stderr] " + ($eTxt.Trim() -split "`r?`n")[0]) }
}

Write-Output ''
Write-Output '=== ② 四支探针（独立重建的 exe）==='
Run-Probe 'desktop-layer' @('--probe-desktop-layer')
Run-Probe 'duplication'   @('--probe-duplication')
Run-Probe 'dwm-backdrop'  @('--probe-dwm-backdrop')
Run-Probe 'glass-chain'   @('--probe-glass-chain')
Run-Probe 'help'          @('--help')
Run-Probe 'version'       @('--version')
