#requires -Version 7.0
# build-b1.cmd 修复后的**双向验证**（门禁 0）：
#   ① 必然失败条件（独占锁 exe + 推新 .obj → ninja 必然重试链接）→ 必须 [FAIL] 且 exit≠0；
#   ② 正常条件 → 必须 [OK] 且 exit=0，exe 产出且体积合理。
# 另验证：从**别的**工作目录调用也能工作（脚本内已 cd /d "%~dp0.."）。
$ErrorActionPreference = 'Continue'
$root = 'C:\Users\19155\Desktop\MacFolder'
$exePath = Join-Path $root 'build\bin\MacFolder.exe'
$obj = Join-Path $root 'build\CMakeFiles\MacFolder.dir\src\ui\LayoutEngine.cpp.obj'
$cmdPath = Join-Path $root 'tools\build-b1.cmd'

function Smart([string]$f) {
  if (-not (Test-Path -LiteralPath $f)) { return '' }
  $b = [IO.File]::ReadAllBytes($f); if ($b.Length -eq 0) { return '' }
  try { return [Text.UTF8Encoding]::new($false, $true).GetString($b) }
  catch { return [Text.Encoding]::GetEncoding(936).GetString($b) }
}
function Run1([string]$line, [string]$tag, [string]$wd) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt'); $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', $line) -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(300)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 250 }
  return [pscustomobject]@{ Code = $p.ExitCode; Out = (Smart $o); Err = (Smart $e) }
}

# 文件卫生检查：ASCII-only + CRLF
$bytes = [IO.File]::ReadAllBytes($cmdPath)
$hi = 0; $crlf = 0; $bare = 0
for ($i = 0; $i -lt $bytes.Length; $i++) {
  if ($bytes[$i] -ge 0x80) { $hi++ }
  if ($bytes[$i] -eq 10) { if ($i -gt 0 -and $bytes[$i - 1] -eq 13) { $crlf++ } else { $bare++ } }
}
Write-Output ("build-b1.cmd: 非ASCII字节={0}  CRLF={1}  裸LF={2}" -f $hi, $crlf, $bare)
Write-Output ''

$lock = $null
try {
  # ---------- ① 必然失败 ----------
  $lock = [IO.File]::Open($exePath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::None)
  (Get-Item -LiteralPath $obj).LastWriteTime = Get-Date
  $r1 = Run1 ('"' + $cmdPath + '" Release') 'v-fail' $root
  Write-Output '① 必然失败条件（exe 被独占 + 链接边变脏）：'
  Write-Output ("   cmd 退出码 = {0}   （期望 ≠0）" -f $r1.Code)
  ($r1.Out -split "`r?`n" | Where-Object { $_ -match '\[OK\]|\[FAIL\]|build stopped' }) | ForEach-Object { Write-Output ('   ' + $_) }
  Write-Output ("   stderr 字节 = {0}" -f $r1.Err.Length)
} finally {
  if ($lock) { $lock.Dispose() }
}

# ---------- ② 正常（且从别的目录调用） ----------
Write-Output ''
$r2 = Run1 ('"' + $cmdPath + '" Release') 'v-ok' $env:TEMP
Write-Output '② 正常条件（并且工作目录 = %TEMP%，验证脚本与 CWD 无关）：'
Write-Output ("   cmd 退出码 = {0}   （期望 0）" -f $r2.Code)
($r2.Out -split "`r?`n" | Where-Object { $_ -match '\[OK\]|\[FAIL\]' }) | ForEach-Object { Write-Output ('   ' + $_) }
Write-Output ("   stderr 字节 = {0}" -f $r2.Err.Length)
Write-Output ("   exe 存在={0} 大小={1}" -f (Test-Path -LiteralPath $exePath), (Get-Item $exePath -ErrorAction SilentlyContinue).Length)
Write-Output ''
$warn = @([regex]::Matches($r2.Out, '(?im)^.*\bwarning\b.*$')).Count
$err = @([regex]::Matches($r2.Out, '(?im)^.*\berror\b.*$')).Count
Write-Output ("   构建输出：warning 行={0}  error 行={1}" -f $warn, $err)
Write-Output ''
Write-Output '判读：① exit≠0 + [FAIL] + ② exit=0 + [OK] ⇒ 构建门禁已两端可反证（修复成立）'
