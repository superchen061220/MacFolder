#requires -Version 7.0
. (Join-Path $PSScriptRoot '_guard.ps1'); Assert-CleanWorkTree
# 展开动画轮（2026-10-15 的 ANIM 提交串）· 独立复检 · 门禁 0 双向证明
#
# 为什么需要这一轮（诚实记录动机）：
#   上一轮独立复检（B4k-recheck-report-20261015，抓出 KI-102）只覆盖到提交 dd109df。
#   之后为"展开动画"连续落了 6 个提交：
#     958203b D28/KI-115 · 023328c KI-116 · ecebba2 D29/KI-117+118
#     be568e0 KI-119 · 3d21184 KI-120 · 6c64b8f Renderer 清理 + UI-v5
#   这 6 个提交**只跑过门禁"全绿"**，没有一次独立复检；而它们恰好是历史上最危险的形态：
#     · D29 删掉了整套方向/翻转契约，并**重写/删除了大量旧断言**（KI-118）——
#       "断言随契约一起作废"是本项目已踩过的坑，必须按**当前代码**重证它们还能抓到缺陷；
#     · KI-116（形变期只允许**单一连续容器**）是**靠 6× 放大目视**发现的，从未有过机器断言；
#     · KI-119 / KI-120 是"捕获路径改变"与"收起方向反了"两个真缺陷。
#
# 做法（照 tools/recheck/b4k-gate-proof.ps1 先例）：
#   控制组：全绿（否则后面"报红"无意义）
#   每个破坏点：注入（必须唯一命中）→ 构建必须成功且**真的重编译** → 三支门禁必须报红
#              且**指定断言**出现在 FAIL 行 → 按原文还原（sha256 逐字节校对）
#   收尾：touch 强制重编译（遵 KI-080）→ 三支门禁必须**回绿**
#   另附：定序帧端点与收起/展开态基线的 **sha256 逐字节** 对照（KI-108 的硬判据）
#
# ⚠ 本脚本会**临时修改产品源文件**并在结束时还原。若中途被强杀，用：
#     git checkout -- src/ui/Renderer.cpp src/ui/FolderWindow.cpp src/ui/LayoutEngine.cpp
#
# 用法：pwsh -NoProfile -File tools/recheck/anim-gate-proof.ps1
# 退出码：0 = 每个破坏点都"能红"、还原后"能绿"（PROOF PASS）；2 = 有破坏点未被抓到或未回绿
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root    = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp   = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\ANIM-recheck-gate-proof-{0}.log" -f $stamp)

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
# ⚠ 读回必须带重试（首次运行实测踩到）：Start-Process 退出后重定向文件句柄可能尚未释放，
#   直接 ReadAllText 会抛 "being used by another process" ⇒ 该栏被静默读成空串，
#   于是"真的重编译=是/否"变成假结论（KI-122）。抄 run-gate.ps1 的 Read-TextShared。
function Read-TextShared([string]$p) {
  for ($i = 0; $i -lt 20; $i++) {
    try {
      if (-not (Test-Path -LiteralPath $p)) { return '' }
      $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
      return $t
    } catch { Start-Sleep -Milliseconds 100 }
  }
  return ''
}

function Run-Capture([string]$exe, [string[]]$argv, [string]$tag, [string]$wd) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt')
  $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $wd -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(900)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 300 }
  Start-Sleep -Milliseconds 120
  return [pscustomobject]@{ Code = $p.ExitCode; Out = (Read-TextShared $o); Err = (Read-TextShared $e) }
}

$ps       = (Get-Command pwsh).Source
$buildCmd = Join-Path $root 'tools\build-b1.cmd'
$exePath  = Join-Path $root 'build\bin\MacFolder.exe'
$gatePath = Join-Path $root 'tools\recheck\run-gate.ps1'

$renderCpp = Join-Path $root 'src\ui\Renderer.cpp'
$folderCpp = Join-Path $root 'src\ui\FolderWindow.cpp'
$layoutCpp = Join-Path $root 'src\ui\LayoutEngine.cpp'

function Invoke-Build([string]$tag) {
  # ⚠ "真的重编译"必须**实测**而不是只看日志字符串（KI-080 假绿的教训）：
  #   同时记录构建前后 exe 的 sha256 —— 本机 MSVC 构建**不是逐字节可复现**的
  #   （实测：源码逐字节还原后重建，exe sha256 仍会变），所以"exe 变了"= 真的重新链接过。
  $before = Sha256 $exePath
  $b = Run-Capture 'cmd.exe' @('/c', ('"' + $buildCmd + '" Release')) ($tag + '-build') $root
  $after = Sha256 $exePath
  $recompiled = ($b.Out -match 'Building CXX object')
  return [pscustomobject]@{ Code = $b.Code; Recompiled = $recompiled
    ExeBefore = $before; ExeAfter = $after; ExeChanged = ($before -ne $after)
    Out = $b.Out; Err = $b.Err }
}

# 参数说明（供调用方对照）：Emit-Build 打印"日志显示重编译 / exe sha256 变化"两个信号
# 三支门禁（独立复检跑**全套**，不只跑承载断言的单支）
function Invoke-Gates([string]$tag) {
  $env:MF_GATE_TAG = $tag
  $r = Run-Capture $ps @('-NoProfile', '-File', ('"' + $gatePath + '"')) ($tag + '-gate') $root
  $rows = @($r.Out -split "`r?`n")
  # run-gate.ps1 把报告里的 FAIL 行原样缩进 4 空格输出（没有 "| " 前缀）
  $fails = @($rows | Where-Object { $_ -match '^ {4}FAIL ' } | ForEach-Object { $_.Trim() })
  $sum = @($rows | Where-Object { $_ -match '^--- ' })
  return [pscustomobject]@{ Code = $r.Code; Text = $r.Out; Fails = $fails; Summary = $sum }
}

# 构建结果统一输出：日志信号 + exe sha256 变化（两个独立信号，避免"假绿/假否"）
function Emit-Build([string]$label, $b) {
  $mark = '否（ninja 无编译动作）'
  if ($b.Recompiled) { $mark = '是（ninja 编译过 CXX）' }
  Emit ("  {0}构建 exit={1} 日志显示重编译={2} exe sha256 变化={3}" -f $label, $b.Code, $mark, $b.ExeChanged)
  if ($b.ExeChanged) { Emit ("    exe: {0} → {1}" -f $b.ExeBefore, $b.ExeAfter) }
}

Emit '# 展开动画轮（ANIM 提交串）· 独立复检 · 门禁 0 双向证明'
Emit '命令: pwsh -NoProfile -File tools/recheck/anim-gate-proof.ps1'
Emit ("环境: PowerShell {0}" -f $PSVersionTable.PSVersion)
Emit ("时间: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Emit '复检对象（上次复检 dd109df 之后触及产品代码的全部提交）:'
Emit '  958203b D28/KI-115 · 023328c KI-116 · ecebba2 D29/KI-117+118 · be568e0 KI-119 · 3d21184 KI-120 · 6c64b8f Renderer 清理 + UI-v5'
Emit ("Renderer.cpp   原 sha256: {0}" -f (Sha256 $renderCpp))
Emit ("FolderWindow.cpp 原 sha256: {0}" -f (Sha256 $folderCpp))
Emit ("LayoutEngine.cpp 原 sha256: {0}" -f (Sha256 $layoutCpp))
Emit '--- 原始输出开始 ---'

$origText = @{}
$origHash = @{}
foreach ($f in @($renderCpp, $folderCpp, $layoutCpp)) {
  $origText[$f] = Read-Text $f
  $origHash[$f] = Sha256 $f
}

$results = [System.Collections.Generic.List[object]]::new()

function Restore-All {
  foreach ($f in @($renderCpp, $folderCpp, $layoutCpp)) {
    if ($origText.ContainsKey($f)) { Write-Text $f $origText[$f] }
  }
}

# ============================================================
# 控制组：未改动源码 ⇒ 三支门禁必须全绿
# ============================================================
Emit ''
Emit '## 控制组（未改动源码；门禁必须全绿，否则"报红"无意义）'
$bc = Invoke-Build 'animrc-ctl'
Emit-Build '' $bc
if ($bc.Code -ne 0) { Emit '  FAIL 控制组构建失败 —— 复检无法进行'; Restore-All; exit 2 }
$gc = Invoke-Gates 'animrc-ctl'
Emit ("  门禁 exit={0}" -f $gc.Code)
foreach ($s in $gc.Summary) { Emit ('  ' + $s.Trim()) }
if ($gc.Fails.Count -gt 0) { foreach ($f in $gc.Fails) { Emit ('    | ' + $f) } }
$ctlGreen = ($gc.Code -eq 0) -and ($gc.Fails.Count -eq 0)
Emit ("  控制组结论: {0}" -f ($(if ($ctlGreen) { '全绿（可用作基线）' } else { 'FAIL（基线不绿，后续判定无效）' })))
if (-not $ctlGreen) { Restore-All; exit 2 }

# ---- 定序帧端点：与收起态/展开态基线 **sha256 逐字节** 对照（KI-108 的硬判据）----
Emit ''
Emit '## 定序帧端点逐字节对照（I-1）'
$wd = Join-Path $env:TEMP 'mf-gate-animrc-ctl-test-widget'
$pairs = @(
  @{ a = 'anim-lp-000.png'; b = 'expand-01-收起态.png'; what = '形变起点(p=0) vs 收起态' },
  @{ a = 'anim-lp-100.png'; b = 'expand-03-展开完成.png'; what = '形变终点(p=1) vs 展开态' }
)
$byteOk = $true
foreach ($pr in $pairs) {
  $fa = Join-Path $wd $pr.a; $fb = Join-Path $wd $pr.b
  $ha = Sha256 $fa; $hb = Sha256 $fb
  $same = ($ha -eq $hb) -and ($ha -ne '<missing>')
  if (-not $same) { $byteOk = $false }
  $mark = if ($same) { 'OK' } else { 'FAIL' }
  Emit ("  {0}: {1}  {2} vs {3} 一致={4}" -f $pr.what, $mark, $ha.Substring(0, [Math]::Min(12, $ha.Length)), $hb.Substring(0, [Math]::Min(12, $hb.Length)), $same)
}

# ============================================================
# 破坏点执行器
# ============================================================
function Break-And-Check {
  param(
    [string]$Title,
    [string]$File,
    [string]$Needle,
    [string]$Replacement,
    [string[]]$ExpectAnyFailSubstrings,
    [string]$Tag,
    [string]$Why
  )
  Emit ''
  Emit ("## {0}" -f $Title)
  Emit ("  破坏点说明: {0}" -f $Why)
  $text = Read-Text $File
  $hits = ([regex]::Matches($text, [regex]::Escape($Needle))).Count
  if ($hits -ne 1) {
    Emit ("  FAIL 注入点未唯一命中（命中 {0} 次）—— 夹具本身不可信，计为失败" -f $hits)
    $results.Add([pscustomobject]@{ Name = $Title; Kind = 'ANCHOR-MISS'; Detail = "命中 $hits 次" })
    return
  }
  Write-Text $File ($text.Replace($Needle, $Replacement))
  Emit '  已注入（唯一命中）'

  $b = Invoke-Build $Tag
  Emit-Build '' $b
  if ($b.Code -ne 0) {
    Emit '  FAIL 破坏后构建失败（无法判定门禁行为）'
    $results.Add([pscustomobject]@{ Name = $Title; Kind = 'BUILD-FAIL'; Detail = '破坏后构建失败' })
    return
  }
  if (-not $b.ExeChanged) {
    Emit '  FAIL 注入后 exe 未重新链接（KI-080 假绿风险）—— 计为失败'
    $results.Add([pscustomobject]@{ Name = $Title; Kind = 'NO-RECOMPILE'; Detail = 'exe sha256 未变化' })
    return
  }

  $g = Invoke-Gates $Tag
  Emit ("  门禁 exit={0}" -f $g.Code)
  foreach ($s in $g.Summary) { Emit ('  ' + $s.Trim()) }
  $head = @($g.Fails | Select-Object -First 8)
  foreach ($f in $head) { Emit ('    | ' + $f) }
  if ($g.Fails.Count -gt $head.Count) { Emit ("    | …另有 {0} 条" -f ($g.Fails.Count - $head.Count)) }

  $red = ($g.Code -ne 0) -and ($g.Fails.Count -gt 0)
  $hit = $false
  foreach ($sub in $ExpectAnyFailSubstrings) {
    if (@($g.Fails | Where-Object { $_ -like ('*' + $sub + '*') }).Count -gt 0) { $hit = $true; break }
  }

  if ($ExpectAnyFailSubstrings.Count -eq 0) {
    # 覆盖探针：只关心"有没有任何断言抓到"
    if ($red) {
      Emit '  结论: 被断言抓到（覆盖存在）'
      $results.Add([pscustomobject]@{ Name = $Title; Kind = 'COVERED'; Detail = "fail=$($g.Fails.Count)" })
    } else {
      Emit '  结论: **未被任何断言抓到** ⇒ 断言缺位（登记 known-issues，属 coverage gap）'
      $results.Add([pscustomobject]@{ Name = $Title; Kind = 'GAP'; Detail = "exit=$($g.Code) fail=$($g.Fails.Count)" })
    }
  } elseif ($red -and $hit) {
    Emit '  结论: pass（破坏确实被**指定断言**报红）'
    $results.Add([pscustomobject]@{ Name = $Title; Kind = 'CAUGHT'; Detail = "fail=$($g.Fails.Count)" })
  } else {
    Emit ("  FAIL 未按预期报红：exit={0} fail={1} 指定断言命中={2}" -f $g.Code, $g.Fails.Count, $hit)
    $results.Add([pscustomobject]@{ Name = $Title; Kind = 'NOT-CAUGHT'; Detail = "exit=$($g.Code) fail=$($g.Fails.Count) 命中=$hit" })
  }
}

# ============================================================
# ① KI-121 / KI-124：形变期容器的「在场 + 唯一 + 内容不塌陷」
#    这段断言是 2026-10-15 复检轮**新补**的（此前完全空缺），所以它自己必须先被反证。
#    两个方向各破一次：
#      ①-a 回到 KI-116 前的写法：收起趟画**自己的**收起态容器 ⇒ 重叠区两个不同几何 + 块那段只有块大 ⇒ 必红
#      ①-b 回到 KI-124 的缺陷写法：收起趟**什么都不画** ⇒ 面板权重为 0 的那段整帧无容器 ⇒ 必红
# ============================================================
Break-And-Check -Title '①-a 破坏：形变期收起趟改画自己的收起态容器（KI-116 前的写法）' -File $renderCpp `
  -Needle '      s.morphContainerAsPanel = true;' `
  -Replacement '      s.morphContainerAsPanel = false;   // DELIBERATE-BREAK: 回到"两个容器"' `
  -ExpectAnyFailSubstrings @('形变全程容器唯一', '形变全程容器在场') -Tag 'animrc-p1a' `
  -Why '两趟画不同半径的容器 ⇒ 重叠区两条轮廓（KI-116）；块趟单独那段容器只有块那么大 ⇒ 中段行边缘透明'

Restore-All
Emit ''
Emit ("## 还原（①-a 之后）sha256 一致={0}" -f ((Sha256 $renderCpp) -eq $origHash[$renderCpp]))

Break-And-Check -Title '①-b 破坏：形变期收起趟什么都不画（KI-124 的缺陷写法）' -File $renderCpp `
  -Needle '      s.morphContainerAsPanel = true;' `
  -Replacement '      s.morphSuppressContainer = true;   // DELIBERATE-BREAK: KI-124 的缺陷写法' `
  -ExpectAnyFailSubstrings @('形变全程容器在场', '形变全程内容量只增不减') -Tag 'animrc-p1b' `
  -Why '面板趟权重为 0 的那一段（p∈(0.02,0.15)）整帧没有容器 ⇒ 空白帧 + 内容先塌陷再弹回'

Restore-All
Emit ''
Emit ("## 还原（①-b 之后）sha256 一致={0}" -f ((Sha256 $renderCpp) -eq $origHash[$renderCpp]))

# ============================================================
# ② D29：面板**以块中心为中心**（居中放大）
#    破坏 = 面板向右偏 8 DIP（等价于旧"朝某一侧展开"的落位）
# ============================================================
Break-And-Check -Title '② 破坏：面板不再居中于块（右偏 8 DIP，D29 回退）' -File $layoutCpp `
  -Needle '  double pl = ocx - pw / 2.0;' `
  -Replacement '  double pl = ocx - pw / 2.0 + 8.0;   // DELIBERATE-BREAK: 不再居中' `
  -ExpectAnyFailSubstrings @('居中放大：面板中心 == 块中心（X', '居中放大（真窗口）：面板中心 ≈ 块中心（X') `
  -Tag 'animrc-p2' `
  -Why 'D29 的判据是"面板中心 == 块中心"；偏移后居中/对称类断言必须报红'

Restore-All
Emit ''
Emit ("## 还原（②之后）sha256 一致={0}" -f ((Sha256 $layoutCpp) -eq $origHash[$layoutCpp]))

# ============================================================
# ③ KI-119：捕获转移路（SetCapture 路径）的"点窗外 ⇒ 收起"
#    注意：**故意不用**作者自己验证过的那条路（prove-outside-click.ps1 破坏的是
#    WM_LBUTTONDOWN 的 None 分支）；这里破坏**另一条**互补路径 WM_CAPTURECHANGED，
#    独立复检的意义就在于换一条路证。
# ============================================================
Break-And-Check -Title '③ 破坏：WM_CAPTURECHANGED 那条"点窗外 ⇒ 收起"路径失效（KI-119 另一条路）' -File $folderCpp `
  -Needle '      if (expanded_ && wasHeld) {' `
  -Replacement '      if (false && expanded_ && wasHeld) {   // DELIBERATE-BREAK' `
  -ExpectAnyFailSubstrings @('面板外点击收起：捕获转移 → 收起') `
  -Tag 'animrc-p3' `
  -Why 'KI-119 的两条路互补；作者验的是 WM_LBUTTONDOWN 的 None 分支，这里验捕获转移那条'

Restore-All
Emit ''
Emit ("## 还原（③之后）sha256 一致={0}" -f ((Sha256 $folderCpp) -eq $origHash[$folderCpp]))

# ============================================================
# ④ KI-120：收起动画的**起点**必须来自展开态包围盒缓存
#    破坏 = 回到"读 layout_.widget"（收起时它已被覆写成收起包围盒 ⇒ from==to ⇒ 一帧跳完）
# ============================================================
Break-And-Check -Title '④ 破坏：收起动画起点退回读 layout_.widget（KI-120 根因复现）' -File $folderCpp `
  -Needle '  *expanded = expanded_ ? layout_.widget : expandedWidgetRect_;' `
  -Replacement '  *expanded = layout_.widget;   // DELIBERATE-BREAK: 回到 KI-120 的根因' `
  -ExpectAnyFailSubstrings @('收起动画：**开头**窗口仍在展开态附近', '收起动画：中途窗口尺寸') `
  -Tag 'animrc-p4' `
  -Why '收起的唯一起点来源是 expandedWidgetRect_ 缓存；去掉缓存 ⇒ from==to ⇒ 第一帧缩到最小'

Restore-All
Emit ''
Emit ("## 还原（④之后）sha256 一致={0}" -f ((Sha256 $folderCpp) -eq $origHash[$folderCpp]))

# ============================================================
# 收尾：逐字节一致 + touch 强制重编译（KI-080） + 门禁必须回绿
# ============================================================
Emit ''
Emit '## 还原后回绿验证'
$okRender = ((Sha256 $renderCpp) -eq $origHash[$renderCpp])
$okFolder = ((Sha256 $folderCpp) -eq $origHash[$folderCpp])
$okLayout = ((Sha256 $layoutCpp) -eq $origHash[$layoutCpp])
Emit ("  Renderer.cpp 逐字节一致={0}  FolderWindow.cpp={1}  LayoutEngine.cpp={2}" -f $okRender, $okFolder, $okLayout)

foreach ($f in @($renderCpp, $folderCpp, $layoutCpp)) { (Get-Item -LiteralPath $f).LastWriteTime = Get-Date }
$br = Invoke-Build 'animrc-back'
Emit-Build '还原后' $br
$gr = Invoke-Gates 'animrc-back'
Emit ("  还原后门禁 exit={0}" -f $gr.Code)
foreach ($s in $gr.Summary) { Emit ('  ' + $s.Trim()) }
if ($gr.Fails.Count -gt 0) { foreach ($f in $gr.Fails) { Emit ('    | ' + $f) } }
$greenBack = ($gr.Code -eq 0) -and ($gr.Fails.Count -eq 0)
Emit ("  还原后结论: {0}" -f ($(if ($greenBack) { 'pass（全绿）' } else { 'FAIL（未回绿）' })))
# KI-080 护栏：若还原后 exe 根本没重新链接，则"回绿"可能是在跑**破坏版**的 exe（假绿）
$restoreRebuilt = $br.ExeChanged
Emit ("  还原后 exe 确实重新链接={0}（false ⇒ 回绿不可信，KI-080 假绿风险）" -f $restoreRebuilt)

Emit '--- 原始输出结束 ---'
Emit ''
foreach ($r in $results) { Emit ("  [{0}] {1} — {2}" -f $r.Kind, $r.Name, $r.Detail) }
$gapN    = @($results | Where-Object { $_.Kind -eq 'GAP' }).Count
$badN    = @($results | Where-Object { $_.Kind -in @('NOT-CAUGHT', 'ANCHOR-MISS', 'BUILD-FAIL', 'NO-RECOMPILE') }).Count
Emit ("破坏点 {0} 个：抓到={1} 断言缺位={2} 未能抓到/失败={3}" -f `
      $results.Count, @($results | Where-Object { $_.Kind -in @('CAUGHT', 'COVERED') }).Count, $gapN, $badN)
Emit ("逐字节还原一致={0}  还原后回绿={1}  还原后确实重建={2}  定序帧端点逐字节一致={3}" -f ($okRender -and $okFolder -and $okLayout), $greenBack, $restoreRebuilt, $byteOk)
$proofPass = ($badN -eq 0) -and $okRender -and $okFolder -and $okLayout -and $greenBack -and $restoreRebuilt -and $byteOk
if ($proofPass -and $gapN -eq 0) {
  Emit '结论: pass（破坏必红 · 还原必绿 · 端点逐字节一致 三段成立）'
} elseif ($proofPass) {
  Emit ("结论: 技术证明通过，但**有 {0} 个覆盖缺口**（断言缺位，须登记 known-issues）" -f $gapN)
} else {
  Emit '结论: fail（双向证明未成立，须登记 known-issues）'
}

$dir = Split-Path $logPath -Parent
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
Write-Output ("证据: {0}" -f $logPath)

if ($proofPass -and $gapN -eq 0) { exit 0 }
if ($proofPass) { exit 1 }   # 1 = 证明通过但有覆盖缺口（需要登记）
exit 2
