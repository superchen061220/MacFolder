#requires -Version 7.0
# B5 · 独立复检：破坏点覆盖（门禁 0）
#
# 目的（照 D55 复检的做法）：不只问"门禁现在绿不绿"，而是问"**如果实现坏了，门禁能不能抓到**"。
#   对 B5 的每条关键接线各注入一处**真实缺陷**，重编，跑门禁，断言它变红；然后还原、重编、再断言回绿。
#
# 与既有 prove-*.ps1 的区别：那些是"某一轮的单项证明"；这里一次覆盖 B5 的 6 个破坏点，
#   任何一个"抓不到"都会让本脚本失败 —— 这比"绿了就说没问题"多一层证据。
#
# 用法：pwsh -NoProfile -File tools/recheck/b5-recheck-breaks.ps1 [-SkipBuild]
# 退出码：0 = 所有破坏点都被抓到且还原后回绿；2 = 有破坏点漏掉（覆盖缺口）

param([switch]$SkipBuild)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
Set-Location $root
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$logPath = Join-Path $root ("docs\evidence\B5-recheck-breaks-{0}.log" -f $stamp)
$lines = [System.Collections.Generic.List[string]]::new()
function Emit([string]$s) { $lines.Add($s); Write-Output $s }

function Run-Capture([string]$exe, [string[]]$argv, [string]$tag) {
  $o = Join-Path $env:TEMP ($tag + '.out.txt')
  $e = Join-Path $env:TEMP ($tag + '.err.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(600)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 200 }
  return $p.ExitCode
}

# ---- 破坏点定义：文件 / 原文 / 替换 / 预期被哪一支抓到 ----
$breaks = @(
  @{
    Id = 'B1'; What = '撤销「移除引用」不恢复 owned 副本'
    File = 'src/ui/FolderWindowB5.cpp'
    From = '    fileOk = RestoreFromBackup(plan.restoreCopyFrom, plan.restoreCopyTo);'
    To   = '    fileOk = true;   // [BREAK B1] 不恢复副本'
    Expect = 'b5-test-undo'
  },
  @{
    Id = 'B2'; What = '排序后不落盘（只改界面）'
    File = 'src/ui/FolderWindowB5.cpp'
    From = '  ApplyModelAndPersist(L"内部排序 " + std::to_wstring(from) + L" → " + std::to_wstring(toGlobal));'
    To   = '  RebuildRenderItemsFromModel();   // [BREAK B2] 不落盘'
    Expect = 'b5-test-drop'
  },
  @{
    Id = 'B3'; What = '撤销拖出时不检查 destPath 是否存在（§7.9.1 第 2 条）'
    File = 'src/ui/FolderWindowB5.cpp'
    From = 'const bool exists = !rec.dragOut.destPath.empty() &&'
    To   = 'const bool exists = true;   // [BREAK B3] 不再查 destPath'
    Expect = 'b5-test-undo'
  },
  @{
    Id = 'B4'; What = '拖入时不再复制进 owned（直接引用源路径）'
    File = 'src/ui/FolderWindowB5.cpp'
    From = '      if (act != b5::IngestAction::CopyIntoOwned) {'
    To   = '      if (true) {   // [BREAK B4] 一律不复制'
    Expect = 'b5-test-drop'
  },
  @{
    Id = 'B5'; What = '移除引用不删 owned 副本（留下孤儿文件）'
    File = 'src/ui/FolderWindowB5.cpp'
    From = '    rec.ownedBackupPath = BackupOwnedCopy(rec.ownedCopyPath);'
    To   = '    rec.ownedBackupPath = L"";   // [BREAK B5] 不备份也不删'
    Expect = 'b5-test-drop'
  },
  @{
    Id = 'B6'; What = '菜单顺序与冻结清单不一致（把重命名挪到最后）'
    File = 'src/ui/FolderWindowB5.cpp'
    From = '      L"重命名", L"移除引用", L"打开所在目录", L"复制路径", L"以管理员运行", L"属性",'
    To   = '      L"移除引用", L"打开所在目录", L"复制路径", L"以管理员运行", L"属性", L"重命名",   // [BREAK B6]'
    Expect = 'b5-test-drop'
  }
)

Emit ("=== B5 独立复检 · 破坏点覆盖  tag={0} ===" -f $stamp)
$exe = Join-Path $root 'build\bin\MacFolder.exe'

function Build-Once([string]$tag) {
  if ($SkipBuild) { return 0 }
  $b = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', 'tools\build-b1.cmd Release') `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput (Join-Path $env:TEMP "$tag.build.out") `
        -RedirectStandardError (Join-Path $env:TEMP "$tag.build.err")
  $b.WaitForExit()
  return $b.ExitCode
}

# 控制组：先确认原样是绿的
Emit ""
Emit '--- 控制组（未破坏）---'
if ((Build-Once 'ctl') -ne 0) { Emit '[FAIL] 控制组构建失败'; exit 2 }
$ctlDrop = Run-Capture $exe @("--test-drop=$env:TEMP\b5rc-ctl-drop") 'b5rc-ctl-drop'
$ctlUndo = Run-Capture $exe @("--test-undo=$env:TEMP\b5rc-ctl-undo") 'b5rc-ctl-undo'
Emit ("  test-drop exit={0}  test-undo exit={1}  （必须都为 0）" -f $ctlDrop, $ctlUndo)
$anyMiss = $false
if ($ctlDrop -ne 0 -or $ctlUndo -ne 0) { Emit '[FAIL] 控制组就不绿 —— 后面的结论没有意义'; exit 2 }

foreach ($br in $breaks) {
  Emit ""
  Emit ("--- {0}：{1} ---" -f $br.Id, $br.What)
  $path = Join-Path $root $br.File
  $orig = [IO.File]::ReadAllText($path)
  if (-not $orig.Contains($br.From)) {
    Emit ("  [MISS] 没找到要替换的原文（漂移了）—— 记一笔覆盖缺口：{0}" -f $br.From.Trim())
    $anyMiss = $true
    continue
  }
  [IO.File]::WriteAllText($path, $orig.Replace($br.From, $br.To), [Text.UTF8Encoding]::new($false))
  try {
    if ((Build-Once ("brk-" + $br.Id)) -ne 0) { Emit '  [SKIP] 破坏版编译失败（破坏本身不成立）'; $anyMiss = $true; continue }
    $d = Join-Path $env:TEMP ('b5rc-' + $br.Id + '-drop')
    $u = Join-Path $env:TEMP ('b5rc-' + $br.Id + '-undo')
    $rd = Run-Capture $exe @(("--test-drop=" + $d)) ('b5rc-' + $br.Id + '-drop')
    $ru = Run-Capture $exe @(("--test-undo=" + $u)) ('b5rc-' + $br.Id + '-undo')
    Emit ("  test-drop exit={0}  test-undo exit={1}  （期望 {2} 报红）" -f $rd, $ru, $br.Expect)
    $caught = ($rd -ne 0) -or ($ru -ne 0)
    if ($caught) { Emit ('  [CAUGHT] {0} 被门禁抓到' -f $br.Id) } else { Emit ('  [MISS] {0} **没被抓到** —— 真实覆盖缺口' -f $br.Id); $anyMiss = $true }
  } finally {
    # 还原：写回原内容并**推进 mtime**（KI-170 教训：Copy-Item 保留旧时间戳会被 Ninja 判"无需重编"）
    [IO.File]::WriteAllText($path, $orig, [Text.UTF8Encoding]::new($false))
    (Get-Item $path).LastWriteTime = Get-Date
  }
}

# 还原后必须回绿
Emit ""
Emit '--- 还原后（必须回绿）---'
if ((Build-Once 'restore') -ne 0) { Emit '[FAIL] 还原版构建失败'; exit 2 }
$rDrop = Run-Capture $exe @("--test-drop=$env:TEMP\b5rc-restore-drop") 'b5rc-restore-drop'
$rUndo = Run-Capture $exe @("--test-undo=$env:TEMP\b5rc-restore-undo") 'b5rc-restore-undo'
Emit ("  test-drop exit={0}  test-undo exit={1}  （必须都为 0）" -f $rDrop, $rUndo)
if ($rDrop -ne 0 -or $rUndo -ne 0) { $anyMiss = $true }

Emit ''
Emit ("=== RESULT: {0} ===" -f $(if ($anyMiss) { 'GAP (存在覆盖缺口)' } else { 'PROOF PASS（每个破坏点都被抓到，且还原后回绿）' }))
[IO.File]::WriteAllText($logPath, ($lines -join "`r`n"), [Text.UTF8Encoding]::new($false))
Write-Output ("log: {0}" -f $logPath)
exit $(if ($anyMiss) { 2 } else { 0 })
