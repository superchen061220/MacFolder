# B2 收尾：更新 known-issues 头部状态 + 重建 + 提交
$ErrorActionPreference = 'Stop'
$p = 'C:\Users\19155\Desktop\MacFolder\docs\known-issues.md'
$raw = [IO.File]::ReadAllText($p, [Text.Encoding]::UTF8)
$old = 'KI-058/059 待拍板/B7a-2） |'
$new = 'KI-058/059 待拍板/B7a-2）；B2′ 新增 KI-060…064（§13，全部已修复） |'
if ($raw.Contains($old)) { $raw = $raw.Replace($old, $new) } else { Write-Output 'WARN: 头部状态行未找到，跳过' }
[IO.File]::WriteAllText($p, $raw, [Text.UTF8Encoding]::new($false))
Select-String -Path $p -Pattern 'KI-060' | Select-Object -First 1 | ForEach-Object { $_.Line.Substring(0, [Math]::Min(80, $_.Line.Length)) }
