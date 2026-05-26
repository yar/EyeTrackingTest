param(
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"
$Root = Resolve-Path (Join-Path $PSScriptRoot "..")

$VsDevCandidates = @(
    "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat",
    "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat"
)

$VsDev = $VsDevCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $VsDev) {
    throw "Could not find VsDevCmd.bat. Install Visual Studio Desktop development with C++ plus a Windows SDK."
}

$configure = "mise exec -- cmake -S `"$Root`" -B `"$Root\build`" -G Ninja -DCMAKE_BUILD_TYPE=$Configuration"
$build = "mise exec -- cmake --build `"$Root\build`" --config $Configuration"
$command = "`"$VsDev`" -arch=x64 -host_arch=x64 && $configure && $build"

cmd.exe /d /s /c $command
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
