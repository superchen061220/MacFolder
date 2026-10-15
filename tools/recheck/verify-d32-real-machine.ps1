# 真机口径核对（D32）：用**应用自己的运行日志**里那几次**真实 Shell 查询**的结果，核对文档记载。
#
# 诚实性说明（为什么用日志、而不是本脚本自己量）：
#   · 本脚本最初想用 PowerShell + `LVM_GETITEMSPACING` **独立**量一遍，**实测失败**：
#     `FindWindow('Progman')` 与 `FindWindow(null,'Program Manager')` 在本机 PowerShell 进程里**都返回 0**
#     ⇒ 拿不到桌面 `SysListView32`（原因是本机 shell 结构/会话暴露方式与产品那条发现链不同；
#        产品的 DesktopGrid 有自己的发现链与超时保护，见 DesktopGrid.cpp）。
#   · 因此改用**产品运行时真实查询**留下的日志行（`实测步长 px=… baseDpi=… → 归一…`）
#     —— 它比"我另写一份查询"更贴近产品口径，**但性质不同**：这是产品报的数，不是第三方独立量测。
#     ⇒ 本脚本如实标注这一点，不冒充独立复测。
#
# 判据：① 日志里最近一次 `实测步长` 是否与文档记载一致；
#       ② 按该步长 + 真机图形尺寸，用 D32 公式算出的面板尺寸是否等于文档的 325×452。
#
# 用法：pwsh -NoProfile -File tools/recheck/verify-d32-real-machine.ps1
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$logDir = Join-Path $env:APPDATA 'MacFolder'
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

Emit '=== D32 真机口径核对（数据源 = 产品运行日志里的真实 Shell 查询）==='
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("日志目录: {0}" -f $logDir)
Emit '⚠ 性质说明：下列数值由**产品自己查询**得到（非本脚本独立量测）—— 本机 PowerShell 拿不到桌面'
Emit '   SysListView32（FindWindow 两次都返回 0，实测），故不做"第三方独立复测"的声称。'
Emit ''

$logs = Get-ChildItem $logDir -Filter 'MacFolder-*.log' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending
if (-not $logs) { Emit '[SKIP] 没找到产品日志 ⇒ 无法核对（先跑一次 MacFolder.exe）'; exit 3 }

$stepLines = @()
foreach ($f in $logs) {
  $stepLines = @(Select-String -Path $f.FullName -Pattern 'DesktopGrid: 实测步长' -ErrorAction SilentlyContinue)
  if ($stepLines.Count -gt 0) { Emit ("数据源: {0}（该文件内 {1} 条实测步长记录）" -f $f.Name, $stepLines.Count); break }
}
if ($stepLines.Count -eq 0) { Emit '[SKIP] 日志里没有"实测步长"记录（可能一直走缓存/回退）'; exit 3 }

$last = $stepLines[-1].Line.Trim()
Emit ("最近一条: {0}" -f $last)
$m = [regex]::Match($last, '实测步长 px=(\d+)x(\d+) baseDpi=(\d+) → 归一到 dpi=(\d+) 得 (\d+)x(\d+)')
if (-not $m.Success) { Emit '[FAIL] 该行格式与预期不符，脚本判据失效（不要当结论）'; exit 2 }
$rawX = [int]$m.Groups[1].Value; $rawY = [int]$m.Groups[2].Value
$baseDpi = [int]$m.Groups[3].Value
$normDpi = [int]$m.Groups[4].Value
$stepX = [int]$m.Groups[5].Value; $stepY = [int]$m.Groups[6].Value
Emit ("解析: 原值 {0}x{1} @{2}dpi → 归一 {3}x{4} @{5}dpi" -f $rawX, $rawY, $baseDpi, $stepX, $stepY, $normDpi)
Emit ''

# ---- 按 D32 公式 + 真机图形尺寸算面板期望 ----
$spec = 48
try {
  $v = (Get-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\Shell\Bags\1\Desktop' -Name IconSize -ErrorAction Stop).IconSize
  if ($v -in @(16, 32, 48, 96)) { $spec = $v } else { Emit ("⚠ 注册表 IconSize={0} 不在白名单 ⇒ 按产品口径回退 48" -f $v) }
} catch { Emit '⚠ 读注册表 IconSize 失败 ⇒ 按产品口径回退 48' }
$g = [int][math]::Floor($spec * $normDpi / 96.0 + 0.5)
$padPx = [int][math]::Floor(16 * $normDpi / 96.0)      # 产品口径：截断
$mx = [math]::Max([int][math]::Floor(($stepX - $g + 1) / 2), $padPx)
$my = [math]::Max([int][math]::Floor(($stepY - $g + 1) / 2), $padPx)
$expW = 2 * $mx + 3 * $stepX
$expH = 2 * $my + 3 * $stepY
Emit ("图形边长: 规格 {0} @96dpi ⇒ {1} px；16 DIP ⇒ {2} px；dpi={3}" -f $spec, $g, $padPx, $normDpi)
Emit ("D32 公式（3×3）: Mx={0} My={1} ⇒ 面板期望 {2}x{3} px" -f $mx, $my, $expW, $expH)
Emit ''

# ---- 判据 ----
Emit '--- 判据 ---'
$okStep = ($stepX -eq 95) -and ($stepY -eq 128)
Emit ("  [ {0} ] 真机格步 == 文档记载 95x128（产品日志实测 {1}x{2}）" -f $(if ($okStep) { 'OK' } else { 'FAIL —— 文档须勘误或机器不同' }), $stepX, $stepY)
$okDpi = ($normDpi -eq 120)
Emit ("  [ {0} ] dpi == 文档记载 120" -f $(if ($okDpi) { 'OK' } else { 'FAIL/机器不同' }))
$okDoc = ($expW -eq 325) -and ($expH -eq 452) -and ($mx -eq 20) -and ($my -eq 34)
Emit ("  [ {0} ] 按真机格步算出的面板 == 文档 D32 的 325x452（边距 20x34）" -f $(if ($okDoc) { 'OK' } else { 'FAIL —— 文档与真机不符，须勘误' }))
# 夹具保真（KI-133 修复后：探针注入 == 真机）
$okFixture = ($stepX -eq 95) -and ($stepY -eq 128)
Emit ("  [ {0} ] 探针注入值（固定 95x128）== 真机值 ⇒ 夹具保真" -f $(if ($okFixture) { 'OK' } else { 'FAIL —— 夹具与真机分叉（KI-133 同族）' }))

Emit ''
$verdict = ($okStep -and $okDpi -and $okDoc -and $okFixture)
Emit ("=== REAL-MACHINE: {0} ===" -f $(if ($verdict) { 'PASS（产品日志实测口径与文档一致）' } else { 'FAIL' }))
$out = Join-Path $root ("docs\evidence\B7c-D32-real-machine-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
[IO.File]::WriteAllText($out, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $out)
exit $(if ($verdict) { 0 } else { 2 })
