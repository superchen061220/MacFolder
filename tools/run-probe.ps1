#requires -Version 7.0
# 审计用：跑 MacFolder 的某个探针/测试，把 stdout 原始字节存盘并按 UTF-16LE 解码成 UTF-8 日志。
# 用法：pwsh -NoProfile -File tools/run-probe.ps1 -Args '--test-widget=...' [-Tag widget]
param(
  [Parameter(Mandatory = $true)][string]$ProbeArgs,
  [string]$Tag = 'probe',
  [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root 'build\bin\MacFolder.exe'
if (-not (Test-Path $exe)) { throw "exe not found: $exe" }
if (-not $OutDir) { $OutDir = Join-Path $root 'docs\evidence\AUDIT-ui-20261022' }
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

$stamp = Get-Date -Format 'HHmmss'
$raw = Join-Path $env:TEMP ("mf-$Tag-$stamp.out.bin")
$err = Join-Path $env:TEMP ("mf-$Tag-$stamp.err.bin")
$argList = @($ProbeArgs)
$p = Start-Process -FilePath $exe -ArgumentList $argList -Wait -PassThru -RedirectStandardOutput $raw -RedirectStandardError $err
$code = $p.ExitCode

$text = ''
if (Test-Path $raw) {
  $bytes = [IO.File]::ReadAllBytes($raw)
  if ($bytes.Length -gt 0) {
    if ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFF -and $bytes[1] -eq 0xFE) {
      $text = [Text.Encoding]::Unicode.GetString($bytes, 2, $bytes.Length - 2)
    } elseif ($bytes.Length -ge 2 -and $bytes[1] -eq 0) {
      $text = [Text.Encoding]::Unicode.GetString($bytes)   # UTF-16LE 无 BOM（Log.cpp 的重定向口径）
    } else {
      $text = [Text.Encoding]::UTF8.GetString($bytes)
    }
  }
}
$errText = ''
if (Test-Path $err) {
  $eb = [IO.File]::ReadAllBytes($err)
  if ($eb.Length -gt 0) { $errText = [Text.Encoding]::UTF8.GetString($eb) }
}

$log = Join-Path $OutDir ("$Tag-$stamp.log")
$head = @(
  "# probe: $ProbeArgs",
  "# exe: $exe",
  "# started: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')",
  "# exit code: $code",
  "--- stdout ---"
) -join "`r`n"
$tail = @("--- stderr ---", $errText, "--- end ---") -join "`r`n"
[IO.File]::WriteAllText($log, $head + "`r`n" + $text + "`r`n" + $tail, [Text.UTF8Encoding]::new($false))
Write-Output "exit=$code log=$log"
if ($text.Length -gt 0) { $text -split "`r?`n" | Select-Object -Last 12 }
Remove-Item -LiteralPath $raw, $err -Force -ErrorAction SilentlyContinue
exit $code
