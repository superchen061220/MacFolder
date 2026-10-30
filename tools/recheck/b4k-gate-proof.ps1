#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# B4j / B4k 施工轮 · 门禁 0 双向证明（独立复检）
#
# 为什么需要这一轮（诚实记录动机）：
#   B4j（提交 2b2d1ab）与 B4k（提交 dd109df）两批改动**只跑过门禁"全绿"**，
#   从未做过破坏性双向证明。项目纪律明写「一个永远失败的夹具与一个永远不会失败的
#   夹具同样危险」—— 只报绿不足以证明断言真的能抓到缺陷。且 B4k 把 CollapsedPx 的
#   语义从"块尺寸"**缩窄**为"仅吸附格口"，B4j 当时建立的结论必须按**当前代码**重证。
#
# 做法（照 B4i 先例 log: docs/evidence/B4i-gate-proof-20261014-2347.log）：
#   对每个破坏点：注入（必须唯一命中）→ 构建必须成功 → 门禁必须报红（exit≠0 + 指定断言 FAIL）
#   → 按 sha256 逐字节还原 → touch 强制重编译 → 门禁必须回绿。
#
# 用法：pwsh -NoProfile -File tools/recheck/b4k-gate-proof.ps1
# 退出码：0 = PROOF PASS（每个破坏点都"能红"，还原后"能绿"）；2 = PROOF FAIL
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root  = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\B4k-gate-proof-{0}.log" -f $stamp)

$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

function Sha256([string]$p) {
  if (-not (Test-Path -LiteralPath $p)) { return '<missing>' }
  return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash
}
function Read-Text([string]$p) { return [IO.File]::ReadAllText($p) }
function Write-Text([string]$p, [string]$s) {
  [IO.File]::WriteAllText($p, $s, [Text.UTF8Encoding]::new($false))
}

# ---- 原始字节落盘 + UTF-8 读回（AGENTS.md 实测教训：管道会按控制台代码页解码）----
function Run-Capture([string]$exe, [string[]]$argv, [string]$tag, [string]$wd) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt')
  $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  $out = if (Test-Path -LiteralPath $o) { [IO.File]::ReadAllText($o, [Text.Encoding]::UTF8) } else { '' }
  $err = if (Test-Path -LiteralPath $e) { [IO.File]::ReadAllText($e, [Text.Encoding]::UTF8) } else { '' }
  return [pscustomobject]@{ Code = $p.ExitCode; Out = $out; Err = $err }
}

$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$exePath  = Join-Path $root 'build\bin\MacFolder.exe'

# 被测源文件（破坏点只动这一个；还原靠 sha256 校对）
$folderCpp = Join-Path $root 'src\ui\FolderWindow.cpp'
$layoutCpp = Join-Path $root 'src\ui\LayoutEngine.cpp'

# 门禁：--test-widget（真窗口集成，承载 B4j/B4k 的全部接线断言）
$outDir = Join-Path $env:TEMP 'mf-b4k-proof-widget'

function Invoke-WidgetGate([string]$tag) {
  if (Test-Path -LiteralPath $outDir) { Remove-Item -LiteralPath $outDir -Recurse -Force -ErrorAction SilentlyContinue }
  New-Item -ItemType Directory -Path $outDir -Force | Out-Null
  # 保证没有常驻实例占用 exe
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $r = Run-Capture $exePath @(('--test-widget=' + $outDir)) $tag $root
  $rep = Join-Path $outDir 'widget-report.txt'
  $text = if (Test-Path -LiteralPath $rep) { [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8) } else { '' }
  # 只统计"非自证 FAIL"（自证行是刻意错的负向用例）
  $fails = @($text -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $sum = [regex]::Matches($text, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  return [pscustomobject]@{
    Code = $r.Code; Text = $text; Fails = $fails
    Checks = if ($sum) { [int]$sum.Groups[1].Value } else { -1 }
    Fail = if ($sum) { [int]$sum.Groups[2].Value } else { -1 }
  }
}

Emit '# B4j / B4k 门禁 0 双向证明（独立复检）'
Emit ("命令: pwsh -NoProfile -File tools/recheck/b4k-gate-proof.ps1")
Emit ("环境: PowerShell {0}" -f $PSVersionTable.PSVersion)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit ("FolderWindow.cpp 原 sha256: {0}" -f (Sha256 $folderCpp))
Emit ("LayoutEngine.cpp 原 sha256: {0}" -f (Sha256 $layoutCpp))
Emit '--- 原始输出开始 ---'

$origFolder = Sha256 $folderCpp
$origLayout = Sha256 $layoutCpp
$origFolderText = Read-Text $folderCpp
$origLayoutText = Read-Text $layoutCpp

$results = [System.Collections.Generic.List[object]]::new()

# ============================================================
# 破坏点 ①：块尺寸不再来自注册表查询（模拟"B4k 接线被摘掉"）
#   注入：BlockPx() 直接返回硬编码 DipToPx(96)（即"回到旧契约固定值"）
#   期望：--test-widget 的「块尺寸 == 图形查询值（接线已接上）」必须报红
# ============================================================
function Break-And-Check {
  param(
    [string]$Title,
    [string]$File,
    [string]$Needle,
    [string]$Replacement,
    [string[]]$ExpectAnyFailSubstrings,
    [string]$Tag
  )
  Emit ''
  Emit ("## {0}" -f $Title)
  $text = Read-Text $File
  $hits = ([regex]::Matches($text, [regex]::Escape($Needle))).Count
  if ($hits -ne 1) {
    Emit ("  FAIL 注入点未唯一命中（命中 {0} 次）—— 夹具本身不可信，跳过并计为失败" -f $hits)
    $results.Add([pscustomobject]@{ Name = $Title; Ok = $false; Reason = "注入点命中 $hits 次" })
    return
  }
  Write-Text $File ($text.Replace($Needle, $Replacement))
  Emit ("  已注入（命中 1 次）")

  # 构建
  $b = Run-Capture 'cmd.exe' @('/c', ('"' + $buildCmd + '" Release')) ($Tag + '-build') $root
  $recompiled = ($b.Out -match 'Building CXX object')
  Emit ("  构建 exit={0} stderr={1}字节 真的重编译={2}" -f $b.Code, $b.Err.Length, ($(if ($recompiled) { '是' } else { '否' })))
  if ($b.Code -ne 0) {
    Emit ("  FAIL 破坏后构建失败（无法判定门禁行为）")
    $results.Add([pscustomobject]@{ Name = $Title; Ok = $false; Reason = '破坏后构建失败' })
    return
  }

  # 门禁
  $g = Invoke-WidgetGate ($Tag + '-gate')
  Emit ("  --test-widget exit={0}  checks={1} fail={2}" -f $g.Code, $g.Checks, $g.Fail)
  $head = @($g.Fails | Select-Object -First 6)
  foreach ($f in $head) { Emit ('    | ' + $f) }
  if ($g.Fails.Count -gt $head.Count) { Emit ("    | …另有 {0} 条" -f ($g.Fails.Count - $head.Count)) }

  $hit = $false
  foreach ($sub in $ExpectAnyFailSubstrings) {
    if ($g.Fails -match [regex]::Escape($sub)) { $hit = $true; break }
  }
  $red = ($g.Code -ne 0) -and ($g.Fail -gt 0)
  if ($red -and $hit) {
    Emit ("  ① 结论: pass（破坏确实被指定断言报红）")
    $results.Add([pscustomobject]@{ Name = $Title; Ok = $true; Reason = "fail=$($g.Fail)" })
  } else {
    Emit ("  FAIL 未按预期报红：exit={0} fail={1} 指定断言命中={2}" -f $g.Code, $g.Fail, $hit)
    $results.Add([pscustomobject]@{ Name = $Title; Ok = $false; Reason = "exit=$($g.Code) fail=$($g.Fail) 命中=$hit" })
  }
}

# ---- ① 块尺寸硬编码 ----
Break-And-Check -Title '① 破坏：块尺寸不再查注册表（硬编码 96 DIP）' -File $folderCpp `
  -Needle 'int FolderWindow::BlockPx() const {
  if (blockPx_ > 0) return blockPx_;' `
  -Replacement 'int FolderWindow::BlockPx() const {
  return mf::DipToPx(96, dpi_);   // DELIBERATE-BREAK
  if (blockPx_ > 0) return blockPx_;' `
  -ExpectAnyFailSubstrings @('块尺寸 == 图形查询值（接线已接上）', '块尺寸 = 注入的图形规格') `
  -Tag 'b4k-b1'

# 还原
Write-Text $folderCpp $origFolderText
Emit ''
Emit ("## 还原（破坏①之后）")
Emit ("  FolderWindow.cpp 还原后 sha256: {0}  一致={1}" -f (Sha256 $folderCpp), ((Sha256 $folderCpp) -eq $origFolder))

# ---- ② 吸附格口语义回退（B4j 的语义被回退成"块 = 格口"）----
#   注入：CollapsedPx() 返回块尺寸 → 吸附基准被缩小，吸附断言必须报红
Break-And-Check -Title '② 破坏：吸附格口 = 块尺寸（B4j 语义被回退）' -File $folderCpp `
  -Needle 'int FolderWindow::CollapsedPx() const {
  if (collapsedPx_ > 0) return collapsedPx_;' `
  -Replacement 'int FolderWindow::CollapsedPx() const {
  return BlockPx();   // DELIBERATE-BREAK
  if (collapsedPx_ > 0) return collapsedPx_;' `
  -ExpectAnyFailSubstrings @('吸附格口 == 格口查询值（接线已接上）', '右下夹取精确贴边') `
  -Tag 'b4k-b2'

Write-Text $folderCpp $origFolderText
Emit ''
Emit ("## 还原（破坏②之后）")
Emit ("  FolderWindow.cpp 还原后 sha256: {0}  一致={1}" -f (Sha256 $folderCpp), ((Sha256 $folderCpp) -eq $origFolder))

# ---- ③ 标签不纳入收起态包围盒 ----
Break-And-Check -Title '③ 破坏：标签不纳入收起态包围盒（标签画了但窗口不含它）' -File $layoutCpp `
  -Needle '  if (in.collapsed) {
    RectD u{(double)out.icon.left, (double)out.icon.top,
            (double)out.icon.right, (double)out.icon.bottom};
    if (out.hasLabel) {' `
  -Replacement '  if (in.collapsed) {
    RectD u{(double)out.icon.left, (double)out.icon.top,
            (double)out.icon.right, (double)out.icon.bottom};
    if (false) {   // DELIBERATE-BREAK: 标签不进包围盒' `
  -ExpectAnyFailSubstrings @('收起态包围盒 = 块 ∪ 标签（B4k 公式）', '收起态窗口回块 ∪ 标签包围盒') `
  -Tag 'b4k-b3'

Write-Text $layoutCpp $origLayoutText
Emit ''
Emit ("## 还原（破坏③之后）")
Emit ("  LayoutEngine.cpp 还原后 sha256: {0}  一致={1}" -f (Sha256 $layoutCpp), ((Sha256 $layoutCpp) -eq $origLayout))

# ============================================================
# 还原验证：sha256 逐字节一致 + touch 强制重编译 + 门禁必须回绿
# ============================================================
Emit ''
Emit '## 还原后回绿验证'
$okFolder = ((Sha256 $folderCpp) -eq $origFolder)
$okLayout = ((Sha256 $layoutCpp) -eq $origLayout)
Emit ("  FolderWindow.cpp 逐字节一致={0}  LayoutEngine.cpp 逐字节一致={1}" -f $okFolder, $okLayout)

# touch（遵 KI-080：只还原内容不 touch 时，ninja 可能因时间戳跳过重编译 → "假的回绿"）
(Get-Item -LiteralPath $folderCpp).LastWriteTime = Get-Date
(Get-Item -LiteralPath $layoutCpp).LastWriteTime = Get-Date

$b2 = Run-Capture 'cmd.exe' @('/c', ('"' + $buildCmd + '" Release')) 'b4k-restore-build' $root
$recompiled2 = ($b2.Out -match 'Building CXX object')
Emit ("  还原后构建 exit={0} 真的重编译={1}" -f $b2.Code, ($(if ($recompiled2) { '是' } else { '否' })))
$g2 = Invoke-WidgetGate 'b4k-restore-gate'
Emit ("  还原后 --test-widget exit={0}  checks={1} fail={2}" -f $g2.Code, $g2.Checks, $g2.Fail)
$greenBack = ($g2.Code -eq 0) -and ($g2.Fail -eq 0)
Emit ("  还原后结论: {0}" -f ($(if ($greenBack) { 'pass（全绿）' } else { 'FAIL（未回绿）' })))

Emit '--- 原始输出结束 ---'
$allBreakRed = -not ($results | Where-Object { -not $_.Ok })
$proofPass = $okFolder -and $okLayout -and $greenBack -and $allBreakRed
Emit ''
foreach ($r in $results) { Emit ("  [{0}] {1} — {2}" -f ($(if ($r.Ok) { 'PASS' } else { 'FAIL' }), $r.Name, $r.Reason)) }
Emit ("还原逐字节一致={0}  还原后回绿={1}" -f ($okFolder -and $okLayout), $greenBack)
if ($proofPass) {
  Emit '结论: pass（破坏必红 · 还原必绿 两端成立）'
} else {
  Emit '结论: fail（双向证明未成立，登记 known-issues）'
}

$dir = Split-Path $logPath -Parent
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $logPath)

if ($proofPass) { exit 0 }
exit 2
