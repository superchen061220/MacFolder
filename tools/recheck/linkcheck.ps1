# 全库相对链接校验（B1 复检后）
$ErrorActionPreference='Continue'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
$root = 'C:\Users\19155\Desktop\MacFolder'
$files = Get-ChildItem $root -Recurse -File -Include *.md | Where-Object { $_.FullName -notmatch '\\\.git\\' -and $_.FullName -notmatch '\\build' }
$total = 0; $bad = 0
foreach ($f in $files) {
  $t = [IO.File]::ReadAllText($f.FullName)
  $ms = [regex]::Matches($t, '\]\(([^)#\s]+?)(?:#[^)]*)?\)')
  foreach ($m in $ms) {
    $link = $m.Groups[1].Value
    if ($link -match '^[a-z]+://' -or $link -match '^mailto:') { continue }
    if ($link -match '^<') { continue }
    $total++
    $target = Join-Path $f.DirectoryName $link
    if (-not (Test-Path -LiteralPath $target)) {
      $bad++
      Write-Output ("MISS {0}  ->  {1}" -f $f.FullName.Replace($root+'\',''), $link)
    }
  }
}
Write-Output ("检查文件 = {0} / 相对链接总数 = {1} / 失效 = {2}" -f $files.Count, $total, $bad)
