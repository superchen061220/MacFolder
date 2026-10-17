#requires -Version 7.0
# B5 · 跑一支探针并把 stdout/stderr 按 UTF-8 落盘再读回
#
# 为什么：控制台代码页 936，直接管道读 exe 的 UTF-8 字节会乱码（AGENTS.md 实测教训）。
#   这里 Start-Process -RedirectStandardOutput 落原始字节 → [IO.File]::ReadAllText(UTF8)。
#
# 用法：pwsh -NoProfile -File tools/recheck/run-exe-utf8.ps1 -Exe <exe> -ArgList <arg1,arg2> [-OutLog <file>]
param(
  [Parameter(Mandatory = $true)][string]$Exe,
  [string[]]$ArgList = @(),
  [string]$OutLog = '',
  [string]$WorkDir = ''
)
$ErrorActionPreference = 'Continue'
$o = [IO.Path]::GetTempFileName()
$e = [IO.Path]::GetTempFileName()
$sp = @{
  FilePath = $Exe
  PassThru = $true
  RedirectStandardOutput = $o
  RedirectStandardError = $e
  NoNewWindow = $true
}
if ($ArgList.Count -gt 0) { $sp.ArgumentList = $ArgList }
if ($WorkDir) { $sp.WorkingDirectory = $WorkDir }
$p = Start-Process @sp -Wait
$out = [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8)
$err = [IO.File]::ReadAllText($e, [Text.Encoding]::UTF8)
$all = $out + $err
if ($OutLog) { [IO.File]::WriteAllText($OutLog, $all, [Text.UTF8Encoding]::new($false)) }
$all -split "`r?`n" | Where-Object { $_ -ne '' }
"### exit=$($p.ExitCode)"
Remove-Item $o, $e -Force -ErrorAction SilentlyContinue
exit $p.ExitCode
