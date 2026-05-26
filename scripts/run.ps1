param(
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"
$Root = Resolve-Path (Join-Path $PSScriptRoot "..")
$Exe = Join-Path $Root "build\EyeTrackingTest.exe"

if (-not (Test-Path $Exe)) {
    & (Join-Path $PSScriptRoot "build.ps1") -Configuration $Configuration
}

& $Exe
