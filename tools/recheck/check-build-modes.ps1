#requires -Version 7.0
# Run after tools\build-b1.cmd Release and tools\build-b1.cmd slim.
param([string]$DevDir = 'build', [string]$ReleaseDir = 'build-slim')
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$out = Join-Path $env:TEMP ("mf-modes-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $out | Out-Null

# D74: the application entry point must not create or inject a capture service.
if (Select-String -LiteralPath (Join-Path $root 'src\main.cpp') -Pattern '\b(Set)?CaptureService\b' -Quiet) {
    throw 'CaptureService dependency reintroduced in main.cpp'
}
Write-Output 'PASS startup has no CaptureService dependency'
foreach ($mode in 'dev', 'release') {
    $dev = $mode -eq 'dev'
    $dir = if ($dev) { $DevDir } else { $ReleaseDir }
    $path = [IO.Path]::GetFullPath($dir, $root)
    $files = (Get-Content -Raw -LiteralPath (Join-Path $path 'compile_commands.json') |
        ConvertFrom-Json).file -replace '\\', '/'
    $probes = [bool]($files -match '/src/probe/.*\.cpp$')
    $stub = [bool]($files -match '/tools/no-probes/NoProbeDispatch\.cpp$')
    if ($probes -ne $dev -or $stub -eq $dev) {
        throw "$dir source isolation failed (probes=$probes stub=$stub)"
    }
    $dest = Join-Path $out $mode
    New-Item -ItemType Directory -Path $dest | Out-Null
    $exe = Join-Path $path 'bin\MacFolder.exe'
    $p = Start-Process $exe -WindowStyle Hidden -PassThru -ArgumentList ('"--test-config=' + $dest + '"')
    if (!$p.WaitForExit(30000)) {
        $p.Kill()
        throw "$dir probe dispatch timed out"
    }
    if ($dev) {
        if ($p.ExitCode -ne 0 -or !(Test-Path -LiteralPath (Join-Path $dest 'B6-test-config.md'))) {
            throw "$dir did not run the config probe"
        }
    } elseif ($p.ExitCode -ne 2 -or (Get-ChildItem -Force -LiteralPath $dest)) {
        throw "$dir must reject the probe without writing files"
    }
    Write-Output "PASS $dir probes=$probes stub=$stub exit=$($p.ExitCode)"
}
