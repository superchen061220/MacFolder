#requires -Version 7
# Read-only navigation. No generated index or external search dependency.
param(
    [Parameter(Position=0)][string]$Query,
    [string]$File = '*',
    [ValidateRange(1,50)][int]$Limit = 5,
    [switch]$AllLines
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$src = Join-Path $root 'src'
$files = Get-ChildItem $src -Recurse -File -Include *.cpp,*.h |
    Where-Object {
        $_.Name -like $File -or
        ($_.Directory.Name -in 'Renderer','FolderWindow','ProbeWidget','ProbeRender','ProbeB5' -and ($_.Directory.Name + '.cpp') -like $File) -or
        ($File -eq 'FolderWindow.h' -and $_.Directory.Name -eq 'FolderWindow' -and $_.Extension -eq '.h') -or
        ($File -eq 'ProbeWidget.cpp' -and $_.Name -like 'ProbeWidget*')
    } | Sort-Object FullName
$literal = [regex]::Escape($Query)
if ($Query -match '^KI-\d+$') { $literal += '(?!\d)' }

function Show-Hits($label, $paths, $pattern) {
    if (!$paths) { return }
    $hits = @(Select-String -LiteralPath $paths -Pattern $pattern -Encoding utf8)
    if (!$hits.Count) { return }
    "[$label] $([Math]::Min($Limit,$hits.Count))/$($hits.Count)"
    foreach ($hit in ($hits | Select-Object -First $Limit)) {
        $line = $hit.Line.Trim()
        $start = [Math]::Max(0, $line.IndexOf($Query,[StringComparison]::OrdinalIgnoreCase) - 60)
        if ($line.Length -gt 160) {
            $line = $line.Substring($start,[Math]::Min(160,$line.Length-$start))
        }
        '{0}:{1} {2}' -f [IO.Path]::GetRelativePath($root,$hit.Path),$hit.LineNumber,$line
    }
}

if (!$files) { throw "No source file matches $File" }

if (!$Query -and $File -eq '*') {
    # Gate implementations can live in a different file from their dispatch.
    Show-Hits 'gate implementations' ($files | Where-Object DirectoryName -Like "$src\probe*").FullName '^int RunTest\w+\('
    return
}
$pattern = if ($AllLines) { $literal } else {
    # Approximate signatures and message handlers. Use -AllLines for call sites.
    '^(?=.*' + $literal + ')(?:(?:[\w:*&<>,]+ +)+[\w:~]+\s*\(|\s*case\s+\w+\s*:)'
}
Show-Hits 'source' ($files | Where-Object DirectoryName -NotLike "$src\probe*").FullName $pattern
$probePattern = if ($Query -and $File -eq '*') { $literal } else { $pattern }
Show-Hits 'probe' ($files | Where-Object DirectoryName -Like "$src\probe*").FullName $probePattern
if ($Query -and $File -eq '*') {
    Show-Hits 'issues' "$root/docs/known-issues.md" $literal
}
