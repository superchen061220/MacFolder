#requires -Version 7.0
# 复检补强：验证"弱断言修复"本身可被反证（控制组 / 实验组两组都验）
#
# 问题背景（KI-102）：
#   修复前 BlockSizeForTest / CollapsedSizeForTest **直接返回缓存成员**，
#   产品路径（BlockPx/CollapsedPx）被破坏时缓存不变 ⇒ 断言看不到 ⇒ 门禁假绿。
#
# 本脚本证明两件事，缺一不可：
#   控制组（当前已修代码）：破坏 BlockPx() → 接线断言**必须**报红
#   实验组（把钩子改回读缓存）：同样的破坏 → 接线断言**应当**测不到（重现假绿）
#   若两组结果相同，说明本修复无效或断言仍有其它盲区 → PROOF FAIL
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$root = 'C:\Users\19155\Desktop\MacFolder'
$folderCpp = Join-Path $root 'src\ui\FolderWindow.cpp'
$folderHdr = Join-Path $root 'src\ui\FolderWindow.h'
$exe = Join-Path $root 'build\bin\MacFolder.exe'
$buildCmd = Join-Path $root 'tools\build-b1.cmd'

function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
function RT([string]$p) { [IO.File]::ReadAllText($p) }
function WT([string]$p, [string]$s) { [IO.File]::WriteAllText($p, $s, [Text.UTF8Encoding]::new($false)) }

$origCpp = RT $folderCpp; $origHdr = RT $folderHdr
$shaCpp = Sha $folderCpp; $shaHdr = Sha $folderHdr

function Build {
  $o = Join-Path $env:TEMP 'rev-build.out.txt'
  $p = Start-Process -FilePath 'cmd.exe' -ArgumentList @('/c', ('"' + $buildCmd + '" Release')) `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $o -RedirectStandardError (Join-Path $env:TEMP 'rev-build.err.txt')
  $p.WaitForExit(); return $p.ExitCode
}
function RunWidget([string]$tag) {
  Get-Process MacFolder -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 400
  $dir = Join-Path $env:TEMP ('mf-rev-' + $tag)
  if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force }
  New-Item -ItemType Directory -Path $dir -Force | Out-Null
  $p = Start-Process -FilePath $exe -ArgumentList @(('--test-widget=' + $dir)) -WorkingDirectory $root -PassThru `
        -RedirectStandardOutput (Join-Path $env:TEMP ('rev-' + $tag + '.out.txt')) -RedirectStandardError (Join-Path $env:TEMP ('rev-' + $tag + '.err.txt'))
  $p.WaitForExit()
  $rep = Join-Path $dir 'widget-report.txt'
  $t = if (Test-Path -LiteralPath $rep) { RT $rep } else { '' }
  $fails = @($t -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  $wire = @($fails | Where-Object { $_ -match '接线已接上' })
  return [pscustomobject]@{ Code = $p.ExitCode; Fails = $fails; WireHits = $wire }
}

$breakNeedle = @'
int FolderWindow::BlockPx() const {
  if (blockPx_ > 0) return blockPx_;
'@
$breakRepl = @'
int FolderWindow::BlockPx() const {
  return mf::DipToPx(96, dpi_);   // DELIBERATE-BREAK
  if (blockPx_ > 0) return blockPx_;
'@

# 弱断言（修复前的形态）：钩子直接读缓存成员
$weakNeedle = @'
  int BlockSizeForTest(int* px, bool* fromRegistry) const {
    const int v = BlockPx();              // ← 产品同路径（不再是缓存成员）
'@
$weakRepl = @'
  int BlockSizeForTest(int* px, bool* fromRegistry) const {
    const int v = blockPx_;               // WEAK-BREAK: 改回读缓存（重现假绿）
'@

Write-Output '== 控制组：当前已修代码 + 破坏产品路径 =='
$t1 = RT $folderCpp
if (([regex]::Matches($t1, [regex]::Escape($breakNeedle))).Count -ne 1) { Write-Output 'FAIL 破坏注入点不唯一'; WT $folderCpp $origCpp; exit 2 }
WT $folderCpp ($t1.Replace($breakNeedle, $breakRepl))
$bc = Build
Write-Output ("  构建 exit={0}" -f $bc)
$r1 = RunWidget 'ctrl'
Write-Output ("  --test-widget exit={0} 非自证 FAIL={1} 其中接线断言={2}" -f $r1.Code, $r1.Fails.Count, $r1.WireHits.Count)
$r1.WireHits | ForEach-Object { Write-Output ('    | ' + $_) }
WT $folderCpp $origCpp
Write-Output ("  还原一致={0}" -f ((Sha $folderCpp) -eq $shaCpp))
$ctrlCaught = ($r1.Code -ne 0) -and ($r1.WireHits.Count -gt 0)

Write-Output ''
Write-Output '== 实验组：把 test 钩子改回读缓存（重现修复前的弱断言）+ 同样破坏 =='
$t2 = RT $folderHdr
if (([regex]::Matches($t2, [regex]::Escape($weakNeedle))).Count -ne 1) { Write-Output 'FAIL 弱断言注入点不唯一'; WT $folderCpp $origCpp; WT $folderHdr $origHdr; exit 2 }
WT $folderHdr ($t2.Replace($weakNeedle, $weakRepl))
$t3 = RT $folderCpp
WT $folderCpp ($t3.Replace($breakNeedle, $breakRepl))
$bc2 = Build
Write-Output ("  构建 exit={0}" -f $bc2)
$r2 = RunWidget 'weak'
Write-Output ("  --test-widget exit={0} 非自证 FAIL={1} 其中接线断言={2}" -f $r2.Code, $r2.Fails.Count, $r2.WireHits.Count)
$r2.WireHits | ForEach-Object { Write-Output ('    | ' + $_) }
WT $folderCpp $origCpp; WT $folderHdr $origHdr
Write-Output ("  还原一致: cpp={0} hdr={1}" -f ((Sha $folderCpp) -eq $shaCpp), ((Sha $folderHdr) -eq $shaHdr))
$weakMisses = ($r2.WireHits.Count -eq 0)

Write-Output ''
Write-Output '== 结论 =='
Write-Output ("  控制组接线断言报红（修复有效）: {0}" -f $ctrlCaught)
Write-Output ("  实验组接线断言测不到（假绿重现）: {0}" -f $weakMisses)
if ($ctrlCaught -and $weakMisses) {
  Write-Output '  PROOF PASS：修复确实把"测不到"变成"必须报红"（两组结果相反，差异可归因）'
  exit 0
}
Write-Output '  PROOF FAIL：两组结果未能区分，修复有效性未被证明'
exit 2
