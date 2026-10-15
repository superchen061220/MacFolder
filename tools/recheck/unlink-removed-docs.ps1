# 把指向"待删除旧版文档"的 markdown 链接转成**纯文本**（保留标签、去掉目标）。
# 为什么：用户批准删除这 12 份旧版；项目规则要求"删除前先改掉全部指向它们的引用"，
#   否则 doc-linkcheck 立刻出现断链（当前 709 链接 / 0 断链，必须保持）。
# 保留标签 ⇒ 历史引用仍可读；文件清单与回溯命令集中在 docs/README.md §4。
#
# 用法：pwsh -NoProfile -File <此脚本> [-Apply]
param([switch]$Apply)
$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$root = 'C:\Users\19155\Desktop\MacFolder'
Set-Location $root

$names = @(
  'MacFolder-UI样式与交互-v5.md', 'MacFolder-UI样式与交互-v4.md', 'MacFolder-UI样式与交互-v3.md',
  'Windows桌面程序文件夹-设计-v5.md', 'Windows桌面程序文件夹-设计-v4.md', 'Windows桌面程序文件夹-设计-v3.md',
  'MacFolder-工作流程与批次计划-v7.md', 'MacFolder-工作流程与批次计划-v6.md',
  'MacFolder-工作流程与批次计划-v5.md', 'MacFolder-工作流程与批次计划-v4.md',
  'decisions-v2.md', 'decisions.md'
)

$targets = @((Join-Path $root 'README.md'))
$targets += (Get-ChildItem (Join-Path $root 'docs') -Recurse -Filter '*.md' | ForEach-Object { $_.FullName })

$totalAll = 0
$changed = @()
foreach ($f in $targets) {
  $t = [IO.File]::ReadAllText($f)
  $orig = $t
  $n = 0
  foreach ($name in $names) {
    # 匹配 [标签](可选的 ../ 前缀 + 可选 docs/ + 文件名 + 可选 #锚点)
    $pat = '\[([^\]]*)\]\(' + '((?:\.\./)*(?:docs/)?)' + [regex]::Escape($name) + '(#[^)]*)?\)'
    $m = [regex]::Matches($t, $pat)
    if ($m.Count -gt 0) { $n += $m.Count; $t = [regex]::Replace($t, $pat, '$1') }
  }
  if ($n -gt 0) {
    $rel = $f.Replace($root + '\', '')
    $totalAll += $n
    $changed += [pscustomobject]@{ File = $rel; Count = $n }
    if ($Apply) { [IO.File]::WriteAllText($f, $t, [Text.UTF8Encoding]::new($false)) }
  }
}
$changed | Sort-Object -Property Count -Descending | Format-Table -AutoSize | Out-String | Write-Output
Write-Output ("链接→纯文本：{0} 处，涉及 {1} 个文件（Apply={2}）" -f $totalAll, $changed.Count, $Apply)
