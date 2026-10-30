# tools/recheck/_guard-selftest.ps1
# KI-271 守卫的自测入口（pwsh 7）：干净工作区应放行。
#   用法：pwsh -NoProfile -File tools/recheck/_guard-selftest.ps1
. (Join-Path $PSScriptRoot '_guard.ps1')
Assert-CleanWorkTree
Write-Output 'GUARD-SELFTEST: PASSED (clean worktree accepted)'
