# 正确解码 B1 探针 stdout（Log 在重定向时写 UTF-16LE、无 BOM）
$out = Join-Path $env:TEMP 'mf-recheck'
Get-ChildItem (Join-Path $out 'probe-*.out.txt') | Sort-Object Name | ForEach-Object {
  $raw = [IO.File]::ReadAllBytes($_.FullName)
  # 无 BOM 的 UTF-16LE：偶数字节处大量 0x00
  $zerosOdd = 0; $n = [Math]::Min($raw.Length, 400)
  for ($i = 1; $i -lt $n; $i += 2) { if ($raw[$i] -eq 0) { $zerosOdd++ } }
  $isUtf16 = ($zerosOdd -gt ($n / 2) * 0.8)
  $txt = if ($isUtf16) { [Text.Encoding]::Unicode.GetString($raw) } else { [Text.Encoding]::UTF8.GetString($raw) }
  Write-Output ('===== {0}  (utf16={1}, bytes={2}) =====' -f $_.Name, $isUtf16, $raw.Length)
  Write-Output $txt.TrimEnd("`r", "`n", [char]0)
  Write-Output ''
}
