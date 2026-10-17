#requires -Version 7.0
# B5 · 跑纯逻辑夹具并把结果按 UTF-8 落盘再读回
#   为什么：控件台代码页是 936，直接管道读 exe 的 stdout 会按 GBK 解码 UTF-8 字节 ⇒ 中文全乱。
#   照 AGENTS.md 教训：Start-Process -RedirectStandardOutput 落原始字节 → [IO.File]::ReadAllText(UTF8)。
param(
  [string]$Exe,
  [string]$WorkDir,
  [string]$OutLog
)
$ErrorActionPreference = 'Continue'
$o = [IO.Path]::GetTempFileName()
$e = [IO.Path]::GetTempFileName()
$p = Start-Process -FilePath $Exe -ArgumentList @("`"$WorkDir`"") -PassThru `
       -RedirectStandardOutput $o -RedirectStandardError $e -NoNewWindow -Wait
$out = [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8)
$err = [IO.File]::ReadAllText($e, [Text.Encoding]::UTF8)
$all = $out + $err
if ($OutLog) { [IO.File]::WriteAllText($OutLog, $all, [Text.UTF8Encoding]::new($false)) }
$all -split "`r?`n" | Where-Object { $_ -ne '' }
"### exit=$($p.ExitCode)"
Remove-Item $o, $e -Force -ErrorAction SilentlyContinue
exit $p.ExitCode
