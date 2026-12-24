#requires -Version 7
# Older gate proofs replace literal text in the parent .cpp files.
# Recreate those files in a disposable source tree, leaving the workspace intact.
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$copy = Join-Path ([IO.Path]::GetTempPath()) ("MacFolder-proof-" + [guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $copy
foreach ($name in 'CMakeLists.txt','CMakePresets.json','src','assets','third_party','tools') {
    Copy-Item -LiteralPath (Join-Path $root $name) -Destination $copy -Recurse
}
foreach ($unit in 'ui/FolderWindow','ui/Renderer','probe/ProbeWidget','probe/ProbeRender','probe/ProbeB5') {
    $file = Join-Path $copy "src/$unit.cpp"
    $dir = Split-Path $file -Parent
    $expanded = [IO.File]::ReadAllText($file)
    # Merge independent implementations only in the disposable proof tree.
    $parts = @(Get-ChildItem -LiteralPath (Join-Path $copy "src/$unit") -Filter '*.cpp' -File)
    if ($unit -eq 'probe/ProbeWidget') {
        $parts += Get-ChildItem -LiteralPath $dir -Filter 'ProbeWidget*.cpp' -File | Where-Object Name -ne 'ProbeWidget.cpp'
    }
    foreach ($part in $parts) {
        $expanded += "`n" + [IO.File]::ReadAllText($part.FullName)
        Rename-Item -LiteralPath $part.FullName -NewName ($part.Name + '.part')
    }
    [IO.File]::WriteAllText($file, $expanded)
}
$copy
