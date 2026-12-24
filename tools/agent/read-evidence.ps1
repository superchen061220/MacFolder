#requires -Version 7
# Restore selected historical logs and screenshots to a fresh temporary directory.
param([string]$Filter = '*', [switch]$List)
$ErrorActionPreference = 'Stop'
$archive = Join-Path $PSScriptRoot '../../docs/evidence/archive'
$rows = @(Import-Csv -LiteralPath "$archive/index.csv" | Where-Object Path -Like $Filter)
if (!$rows.Count) { throw "No archived files match $Filter" }
if ($List) { $rows.Path; return }

$dest = Join-Path ([IO.Path]::GetTempPath()) ("MacFolder-evidence-" + [guid]::NewGuid())
$zip = [IO.Compression.ZipFile]::OpenRead((Join-Path $archive '2026-10.zip'))
try {
    foreach ($row in $rows) {
        if ($row.Path -notmatch '^[a-zA-Z0-9_./-]+\.(log|png)$' -or $row.Path.StartsWith('/') -or
            $row.Path.Split('/') -contains '..') { throw "Invalid path $($row.Path)" }
        $file = Join-Path $dest $row.Path
        $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
        $entry = $zip.GetEntry($row.Entry)
        if (!$entry) { throw "Missing archive entry $($row.Entry)" }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $file, $false)
        if ((Get-FileHash -LiteralPath $file).Hash -ne $row.SHA256) {
            throw "Checksum mismatch for $($row.Path)"
        }
    }
} finally {
    $zip.Dispose()
}
$dest
