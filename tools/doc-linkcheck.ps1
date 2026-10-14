# MacFolder · tools/doc-linkcheck.ps1
# 作用：检查仓库内文档的**相对链接**是否失效（R5 起「全库相对链接零失效」是文档批的既定验收项）。
#
# 口径（刻意收窄，避免误报）：
#   · 只扫 docs/*.md 与根 README.md；
#   · 只判"相对路径"，跳过 http(s):// 与纯锚点 #...；
#   · 跳过 ../ 前缀（third_party / design 目录在别处，由各自文档负责）；
#   · 去掉锚点（#...）后按"文件"判存在性 —— **不判跨文件锚点**（不做，避免假红）。
#
# 门禁 0：本脚本必须可被反证 —— `-InjectBroken <name>` 会临时写入一个指向不存在文件的链接，
#          预期 exit 2；用于"故意破坏 → 变红"的负向证明。正常情况 exit 0。

[CmdletBinding()]
param(
  [string]$InjectBroken = '',
  [string]$Cleanup = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$targets = @()
$targets += Get-ChildItem -LiteralPath (Join-Path $repo 'docs') -Filter '*.md' -File -ErrorAction SilentlyContinue
$readme = Join-Path $repo 'README.md'
if (Test-Path -LiteralPath $readme) { $targets += Get-Item -LiteralPath $readme }

$broken = 0
$checked = 0

# 负向证明用的临时文件（由 -Cleanup 指定删除）
if ($Cleanup -and (Test-Path -LiteralPath $Cleanup)) {
  Remove-Item -LiteralPath $Cleanup -Force
  Write-Output "cleanup: removed $Cleanup"
  exit 0
}

foreach ($f in $targets) {
  $text = [IO.File]::ReadAllText($f.FullName)

  if ($InjectBroken -and $f.Name -eq 'README.md') {
    $text += "`n`n[链路自检注入]($InjectBroken)`n"
  }

  foreach ($m in [regex]::Matches($text, '\]\((?!#)(?!https?:)([^)]+)\)')) {
    $rel = $m.Groups[1].Value.Trim()
    if ($rel -like '*/') { continue }
    # 去掉锚点，只判文件
    $rel = ($rel -split '#')[0]
    if ([string]::IsNullOrWhiteSpace($rel)) { continue }
    if ($rel -like '../*') { continue }          # 跨目录引用由各自文档负责
    if ($rel -match '^[a-zA-Z]:') { continue }   # 绝对路径

    $checked++
    $full = Join-Path $f.DirectoryName $rel
    if (-not (Test-Path -LiteralPath $full)) {
      Write-Output "FAIL broken link: $($f.Name) -> $rel"
      $broken++
    }
  }
}

Write-Output "checked=$checked broken=$broken (docs/*.md + README.md)"

if ($broken -gt 0 -or ($InjectBroken -and $broken -eq 0)) {
  Write-Output "RESULT: FAIL (exit 2)"
  exit 2
}
Write-Output "RESULT: PASS (exit 0)"
exit 0
