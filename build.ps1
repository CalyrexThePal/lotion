param(
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release",
    [switch]$RunTests,
    [switch]$DirectGpp,
    [switch]$Clean
)

& (Join-Path $PSScriptRoot "scripts\build_windows.ps1") `
    -Config $Config `
    -RunTests:$RunTests `
    -DirectGpp:$DirectGpp `
    -Clean:$Clean
exit $LASTEXITCODE
