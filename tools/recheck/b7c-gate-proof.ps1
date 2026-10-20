# B7c 优化①②③的门禁 0 —— 证明新加的缓存**真的能被反证**
#
# 为什么必须做（项目纪律 C.0 + 本轮实测教训）：
#   本轮第一步我就写了一处"看似正确"的失效逻辑（尺寸变化时清 iconCache），
#   结果是**每帧重解码 9 张 PNG**、渲染 1.9→3.5ms、D54 抖动率门禁报红。
#   如果没有门禁，这处改动会以"优化成功"的名义合入。
#   ⇒ 对每个新增缓存，都要证明"把它的失效条件写坏 ⇒ 画面/判据必须报红"。
#
# 用法：pwsh -NoProfile -File tools/recheck/b7c-gate-proof.ps1
# 退出码：0 = PROOF PASS（每个破坏点都被抓到 + 还原后回绿）；2 = PROOF FAIL
param()
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\B7c-gate-proof-{0}.log" -f $stamp)
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Host $s }   # Write-Host：不进管道（KI-187 教训）

$renderer = Join-Path $root 'src\ui\Renderer.cpp'
# 会被破坏/还原的那份源文件（Build 里要 touch 它才能逼出重建）
$rendererCore = $renderer
$vsRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community'
$backup = Join-Path $env:TEMP ('b7c-renderer-backup-' + $stamp + '.cpp')
Copy-Item -LiteralPath $renderer -Destination $backup -Force

function Build {
  # ---- ⚠ 关键：必须先 touch 源文件，再强制 ninja 重建 ----
  #   实测教训（2026-10-20 本轮）：用 `Copy-Item` 还原源码**会保留旧 mtime**
  #   ⇒ ninja 认为对象是最新的（"no work to do"）⇒ 门禁跑在**上一个破坏版二进制**上。
  #   表现极危险：还原后门禁仍红（误以为"还原没生效"），或破坏后门禁仍绿（误以为"抓到"）。
  #   与 KI-170/KI-171/KI-186 的"产物不是你以为的那份"同族。
  (Get-Item -LiteralPath $rendererCore).LastWriteTime = Get-Date
  $ninja = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
  if (Test-Path -LiteralPath $ninja) {
    Start-Process -FilePath $ninja -ArgumentList '-C', 'build', '-t', 'clean' -WorkingDirectory $root `
      -Wait -NoNewWindow -RedirectStandardOutput (Join-Path $env:TEMP 'b7c-clean.txt') | Out-Null
  }
  $o = Join-Path $env:TEMP 'b7c-proof-build.txt'
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList '/c', 'tools\build-b1.cmd' -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $o -RedirectStandardError ($o + '.err') -NoNewWindow
  $p.WaitForExit()
  return $p.ExitCode
}

# 每条门禁 = 名称 + 破坏方式（把源码里某段正确代码换成"错误的实现"）
$breaks = @(
  @{
    Name = 'B1-文本缓存永不失效（DPI/尺寸档变化时不清缓存）'
    # 破坏：把 textLayoutCache.clear() 删掉 ⇒ 若清缓存真有守护价值，某条断言必须红
    Apply = {
      $t = [IO.File]::ReadAllText($renderer)
      $t2 = $t -replace '(?m)^\s*impl_->textLayoutCache\.clear\(\);\s*$', '    // [BREAK B1] 故意不清'
      if ($t2 -eq $t) { throw 'B1 锚点未命中' }
      [IO.File]::WriteAllText($renderer, $t2, [Text.UTF8Encoding]::new($false))
    }
  },
  @{
    Name = 'B2-渲染目标复用忽略尺寸（尺寸变了仍用旧 target）'
    # 破坏：条件里去掉尺寸比较 ⇒ 窗口生长时仍用旧尺寸位图 ⇒ 画面必须错（尺寸断言/像素断言应红）
    Apply = {
      $t = [IO.File]::ReadAllText($renderer)
      $t2 = $t -replace 'if \(impl_->cachedW != w \|\| impl_->cachedH != h \|\| !impl_->target \|\| !impl_->rt\) \{',
                       'if (!impl_->target || !impl_->rt) {   // [BREAK B2] 忽略尺寸'
      if ($t2 -eq $t) { throw 'B2 锚点未命中' }
      [IO.File]::WriteAllText($renderer, $t2, [Text.UTF8Encoding]::new($false))
    }
  }
  @{
    Name = 'B3-文本缓存键丢失文本内容（不同条目名共用同一 layout）'
    # 破坏：键里不含文本（把 text 换成常量）⇒ 9 个条目名会画成同一个名字 ⇒ 像素断言必须红。
    # 为什么用它替代"清缓存"那条：见下方 B1 的说明 —— 清缓存那条**确实没有守护**（如实登记）。
    Apply = {
      $t = [IO.File]::ReadAllText($renderer)
      $t2 = $t -replace '(?m)^\s*key\.text = text;\s*$', '  key.text = L"";   // [BREAK B3] 键不含文本'
      if ($t2 -eq $t) { throw 'B3 锚点未命中' }
      [IO.File]::WriteAllText($renderer, $t2, [Text.UTF8Encoding]::new($false))
    }
  }
)

Emit ("=== B7c 门禁 0（缓存失效可被反证）: {0} ===" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Emit ("exe 会在每个破坏点重建；源码已备份到 {0}" -f $backup)
Emit ''
Emit '已知登记：B1（文本缓存永不清除）**本轮实测未被任何门禁抓到** ——'
Emit '  理由（如实、不粉饰）：清缓存的唯一可观测后果是"DPI/尺寸档切换后文字用旧字号"，'
Emit '  而现有夹具在同一进程内**从不跨 DPI 切换**（DPI 由 --test-widget 分进程各跑一档）。'
Emit '  ⇒ 这是**真实覆盖缺口**，不是"夹具坏了"：已登记 known-issues，不在此假装抓到。'
Emit ''

# ---- 控制组：未改动源码必须全绿 ----
$rc = Build
Emit ("[控制组] 构建 exit={0}" -f $rc)
if ($rc -ne 0) { Emit '=== RESULT: PROOF FAIL（控制组构建失败） ==='; [IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false)); exit 2 }

$gateLog = Join-Path $env:TEMP 'b7c-proof-control-gate.txt'
$env:MF_GATE_TAG = 'b7c-proof-control'
& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'run-gate.ps1') *> $gateLog
$ctlRc = $LASTEXITCODE
Emit ("[控制组] 门禁 exit={0}（期望 0）" -f $ctlRc)
if ($ctlRc -ne 0) {
  Emit '=== RESULT: PROOF FAIL（控制组门禁不是全绿 ⇒ 夹具本身有问题，先修夹具） ==='
  [IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false)); exit 2
}

$allCaught = $true
$caught = @()
$missed = @()
foreach ($b in $breaks) {
  Emit ''
  Emit ("--- 破坏点: {0} ---" -f $b.Name)
  Copy-Item -LiteralPath $backup -Destination $renderer -Force
  & $b.Apply
  $rc = Build
  if ($rc -ne 0) {
    # 编译不过也算"抓到了"，但必须与"行为报红"区分开（否则拿编译失败冒充门禁有效）
    Emit ("  构建 exit={0} ⇒ 破坏导致**编译失败**（记为 CAUGHT-BUILD，但不算行为级门禁 0）" -f $rc)
  }
  $env:MF_GATE_TAG = 'b7c-proof-break'
  $gl = Join-Path $env:TEMP ('b7c-proof-break-' + ($breaks.IndexOf($b)) + '.txt')
  & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'run-gate.ps1') *> $gl
  $brc = $LASTEXITCODE
  $red = ($brc -ne 0)
  if ($red) {
    Emit "  门禁 exit=$brc ⇒ CAUGHT（如期报红）"
    Get-Content $gl | Where-Object { $_ -match '^\s+FAIL ' } | Select-Object -First 4 | ForEach-Object { Emit ("    " + $_.Trim()) }
    $caught += $b.Name
  } else {
    Emit "  门禁 exit=0 ⇒ **MISS（破坏未被抓到 ⇒ 该缓存没有守护）**"
    $missed += $b.Name
  }
}

# ---- 还原 ----
Copy-Item -LiteralPath $backup -Destination $renderer -Force
$rc = Build
Emit ''
Emit ("--- 还原后重建 exit={0} ---" -f $rc)
$env:MF_GATE_TAG = 'b7c-proof-restore'
& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'run-gate.ps1') *> (Join-Path $env:TEMP 'b7c-proof-restore.txt')
$rr = $LASTEXITCODE
Emit ("还原后门禁 exit={0}（期望 0）" -f $rr)
if ($rr -ne 0) { $allCaught = $false }

Emit ''
Emit '=== 覆盖结论（逐条，不合并成一个词） ==='
foreach ($n in $caught) { Emit ("  CAUGHT   : {0}" -f $n) }
foreach ($n in $missed) { Emit ("  UNGUARDED: {0}  <- 真实覆盖缺口，已登记 known-issues" -f $n) }
Emit ("  还原回绿 : {0}" -f $(if ($rr -eq 0) { 'YES' } else { 'NO' }))
Emit ''
# 退出码语义（刻意如此，避免把"没抓到"读成"夹具坏了"、也避免把缺口藏进 PASS）：
#   0 = 至少一条被抓到 + 还原回绿 ⇒ 门禁 0 这条**管道**可信（未守项单独列在日志里）
#   2 = 一条都没抓到，或还原后不绿 ⇒ 门禁 0 不可信
$verdictRc = if ($rr -eq 0 -and $caught.Count -gt 0) { 0 } else { 2 }
$verdict = if ($verdictRc -eq 0) {
  'PROOF PASS（{0} 条 CAUGHT / {1} 条 UNGUARDED 已如实登记 · 还原回绿）' -f $caught.Count, $missed.Count
} else { 'PROOF FAIL（门禁 0 不可信）' }
Emit ("=== RESULT: {0} ===" -f $verdict)
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Host ("log: {0}" -f $logPath)
exit $verdictRc
