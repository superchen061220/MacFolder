#requires -Version 7.0
# B2′ 自检：外壳服务三探针的端到端验收（B2-计划-20261012.md 验收标准 2/3/4/6）
# 退出码：0 = 全过；2 = 有失败
# 设计：每条断言两端可反证 —— 断言要真的依赖输出内容，坏输出必须红（b1 复检 KI-053 教训）。

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path $PSScriptRoot -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$out  = Join-Path $root 'docs\evidence\B2-selftest-out'
if (-not (Test-Path -LiteralPath $exe)) { Write-Output 'FAIL exe 不存在'; exit 2 }
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue

$bad = 0
# ⚠ 作用域：函数内 $bad++ 会创建局部副本，父作用域的 $bad 永远是 0（首轮自检实测：
#   2 项 FAIL 仍 exit 0）。必须显式 $script: 作用域 —— 与 KI-053 同族的"门禁自己假绿"。
function Check([string]$name, [bool]$cond, [string]$detail = '') {
  if ($cond) { Write-Output ("OK   {0}  {1}" -f $name, $detail) }
  else { $script:bad++; Write-Output ("FAIL {0}  {1}" -f $name, $detail) }
}
function RunProbe([string]$argsLine) {
  $p = Start-Process -FilePath $exe -ArgumentList $argsLine -Wait -PassThru
  return $p.ExitCode
}

# ---- ① probe-icons：表存在、21 条、ok=18/坏 3 条为 0x80070002、PNG 实数对得上 ----
$rc = RunProbe ('--probe-icons=' + $out)
Check 'probe-icons 退出码 0' ($rc -eq 0) "exit=$rc"
$rep = Join-Path $out 'icons-report.txt'
Check 'icons-report.txt 存在' (Test-Path -LiteralPath $rep)
if (Test-Path -LiteralPath $rep) {
  $t = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8)
  $rows = ($t -split "`n" | Where-Object { $_ -match '^(exe|uwp|doc|net|bad|lnk-)' })
  Check '条目数 = 21' ($rows.Count -eq 21) "rows=$($rows.Count)"
  $okRows  = @($rows | Where-Object { ($_ -split "`t")[2] -eq '1' })
  $badRows = @($rows | Where-Object { ($_ -split "`t")[2] -eq '0' })
  Check 'ok=18' ($okRows.Count -eq 18) "ok=$($okRows.Count)"
  $badHr = @($badRows | Where-Object { $_ -notmatch '0x80070002' })
  Check '坏条目 3 条且全是 0x80070002' (($badRows.Count -eq 3) -and ($badHr.Count -eq 0)) "badHr=$($badHr.Count)"
  Check 'UWP 条目通过（shell:AppsFolder 前缀）' ($okRows | Where-Object { $_ -match '^uwp' }).Count -eq 3
  Check '中文/emoji/超长名条目通过（A8）' (
    ($okRows | Where-Object { $_ -match '中文条目' }).Count -ge 1 -and
    ($okRows | Where-Object { $_ -match '标注条目' }).Count -ge 1 -and
    ($okRows | Where-Object { $_ -match 'lnk-long' -and ($_ -split "`t")[2] -eq '1' }).Count -ge 1)
  $cache = [regex]::Match($t, 'cacheSecondPass=(\d+)/(\d+)')
  Check '二遍缓存命中 = ok 数' ($cache.Groups[2].Value -eq '21' -and $cache.Groups[1].Value -eq '18') $cache.Value
  $pngs = @(Get-ChildItem (Join-Path $out 'icon-cache') -Filter *.png)
  Check 'PNG 文件数 = ok 数(去重 13)' ($pngs.Count -ge 13) "png=$($pngs.Count)"
  # ⚠ 不能写 Check '…' -not ($pngs | Where-Object …)：-not 管道表达式在函数参数绑定下
  #   会假值（实测最小复现）。必须先算成显式布尔再传入。
  $zeroPng = @($pngs | Where-Object { $_.Length -eq 0 })
  Check 'PNG 非 0 字节' ($zeroPng.Count -eq 0) "zero=$($zeroPng.Count)"

  # ⚠ B2′ 复检追加（KI-069）：上面两条只查"文件在 + 非 0 字节"。全透明图、纯色图、
  #   尺寸错误的图**都会让自检全绿** —— "永远通过的夹具"同族。
  #   实测（2026-10-13）：13 个 PNG 内容确实正常（96×96、数千不透明像素），
  #   但此前的断言根本不可能发现异常，属"结论对、门禁弱"。故补三条内容断言。
  Add-Type -AssemblyName System.Drawing
  $undecodable = 0; $badDim = 0; $blank = 0
  foreach ($p in $pngs) {
    $bmp = $null
    try { $bmp = [System.Drawing.Bitmap]::FromFile($p.FullName) } catch { $undecodable++; continue }
    try {
      if ($bmp.Width -ne 96 -or $bmp.Height -ne 96) { $badDim++ }
      $opaque = $false
      # 步长 4 采样（24×24 点），够快且足以识破全透明图
      for ($y = 0; $y -lt $bmp.Height -and -not $opaque; $y += 4) {
        for ($x = 0; $x -lt $bmp.Width; $x += 4) {
          if ($bmp.GetPixel($x, $y).A -gt 0) { $opaque = $true; break }
        }
      }
      if (-not $opaque) { $blank++ }
    } finally { $bmp.Dispose() }
  }
  Check 'PNG 全部可解码' ($undecodable -eq 0) "不可解码=$undecodable"
  Check 'PNG 尺寸均为 96x96' ($badDim -eq 0) "尺寸异常=$badDim"
  Check 'PNG 有真实内容（非全透明）' ($blank -eq 0) "空图=$blank"
} else { $bad++; Write-Output 'FAIL icons 表缺失，后续断言跳过' }

# ---- ② probe-shortcuts：6 lnk 全解析；失效判定三态（KI-067）----
#  列口径: path | ok | hasPath | exists | missing | shellResolvable | ms | target | ...
#  ⚠ KI-067 复检后列数变了（原来只有一列 targetExists）——"有没有路径"与"失没失效"是两件事。
$rc = RunProbe('--probe-shortcuts=' + $out)
Check 'probe-shortcuts 退出码 0' ($rc -eq 0) "exit=$rc"
$srep = Join-Path $out 'shortcuts-report.txt'
if (Test-Path -LiteralPath $srep) {
  $s = [IO.File]::ReadAllText($srep, [Text.Encoding]::UTF8)
  $srows = @(($s -split "`n") | Where-Object { $_ -match '\.lnk\t' })
  Check 'lnk 行数 = 6' ($srows.Count -eq 6) "rows=$($srows.Count)"
  Check '解析成功 6/6' ($srows | Where-Object { ($_ -split "`t")[1] -eq '1' }).Count -eq 6

  $broken = @($srows | Where-Object { $_ -match 'broken\.lnk' })[0]
  $bc = if ($broken) { $broken -split "`t" } else { @() }
  Check '坏链接：hasPath=1 且 exists=0 且 missing=1' (
    $bc.Count -gt 5 -and $bc[2] -eq '1' -and $bc[3] -eq '0' -and $bc[4] -eq '1') "row=$broken"

  # KI-067 的**回归断言**：无目标链接（PIDL-only 类情形）不得被判失效
  $nt = @($srows | Where-Object { $_ -match 'notarget\.lnk' })[0]
  $nc = if ($nt) { $nt -split "`t" } else { @() }
  Check '无目标链接：hasPath=0（确实没有路径）' ($nc.Count -gt 5 -and $nc[2] -eq '0') "row=$nt"
  Check '无目标链接：missing=0（无路径≠失效）' ($nc.Count -gt 5 -and $nc[4] -eq '0') "row=$nt"
  Check '无目标链接：shellResolvable=1（链接自身有效）' ($nc.Count -gt 5 -and $nc[5] -eq '1') "row=$nt"

  $sum = [regex]::Matches($s, 'lnkTotal=(\d+) parsedOk=(\d+) missing=(\d+) noPathUnknown=(\d+)') | Select-Object -Last 1
  Check '汇总：lnkTotal=6 parsedOk=6 missing=1 noPathUnknown=1' (
    $null -ne $sum -and $sum.Groups[1].Value -eq '6' -and $sum.Groups[2].Value -eq '6' -and
    $sum.Groups[3].Value -eq '1' -and $sum.Groups[4].Value -eq '1') $sum.Value
} else { $bad++; Write-Output 'FAIL shortcuts 表缺失' }

# ---- ③ test-launch：退出码 0 = 100/100 成功 + 无残留 + 失败分支生效 ----
$rc = RunProbe '--test-launch=100'
Check 'test-launch=100 退出码 0（100/100 + 无残留 + 失败分支）' ($rc -eq 0) "exit=$rc"
# 对抗输入：次数非法不崩、退出码有意义
$rc = RunProbe '--test-launch=0'
Check 'test-launch=0 不崩（退 0）' ($rc -eq 0) "exit=$rc"
$rc = RunProbe '--test-launch=abc'
Check 'test-launch=abc 不崩（回退 100，退 0）' ($rc -eq 0) "exit=$rc"

# ---- ④ 日志编码：最后一段日志必须是 UTF-8（无 BOM），不是 UTF-16 ----
$log = Get-ChildItem (Join-Path $env:APPDATA 'MacFolder') -Filter 'MacFolder-*.log' |
       Sort-Object LastWriteTime | Select-Object -Last 1
if ($log) {
  $bytes = [IO.File]::ReadAllBytes($log.FullName)
  $isUtf16 = ($bytes.Length -gt 4 -and $bytes[1] -eq 0)
  Check '日志文件为 UTF-8（非 UTF-16LE 字节模式）' (-not $isUtf16)
  $tail = [IO.File]::ReadAllText($log.FullName, [Text.Encoding]::UTF8)
  Check '日志可按 UTF-8 读出 test-launch 结论' ($tail -match 'test-launch 完成 ok=')
  # 残留判定以句柄级为准（pidSnapshotNoise 是 PID 复用噪声，不进判定）——K2′ 实测教训
  # ⚠ [regex]::Match 只取第一个匹配 → 日志含历史失败行时会抓到旧数据（实测：明明全过却报旧 FAIL）。
  #   必须取**最后一次**匹配。
  $lastRun = [regex]::Matches($tail, 'test-launch 完成 ok=(\d+)/(\d+) 失败=\d+ allExited=(\d) handleTimeoutLeft=(\d+)') |
             Select-Object -Last 1
  Check '末次 100 次启动全部退出（句柄级）' ($null -ne $lastRun -and $lastRun.Groups[3].Value -eq '1' -and $lastRun.Groups[4].Value -eq '0') $lastRun.Value
} else { $script:bad++; Write-Output 'FAIL 找不到日志文件' }

Write-Output ''
if ($bad -eq 0) { Write-Output 'B2 自检全部通过。'; exit 0 }
Write-Output "B2 自检失败 $bad 项。"; exit 2
