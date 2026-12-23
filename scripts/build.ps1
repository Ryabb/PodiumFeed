# Builds SimpleSpeakerFeed on Windows and runs the unit tests.
#   .\scripts\build.ps1                               (SDK in C:\sdk\zoom-sdk\x64)
#   .\scripts\build.ps1 -ZoomSdk D:\zoom\x64
param(
    [string]$ZoomSdk = "C:\sdk\zoom-sdk\x64",
    [string]$Config = "Release"
)
# "Continue", not "Stop": in Windows PowerShell 5.1 a native tool's stderr line becomes an
# error record when output is redirected (e.g. to a log file), and "Stop" would abort
# on the first CMake warning. Failures are caught by the $LASTEXITCODE checks instead.
$ErrorActionPreference = "Continue"
Set-Location (Split-Path $PSScriptRoot -Parent)

cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DZOOM_SDK_DIR=$ZoomSdk"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build build --config $Config
if ($LASTEXITCODE) { exit $LASTEXITCODE }
ctest --test-dir build -C $Config --output-on-failure
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$out = Join-Path (Get-Location) "build\$Config"
if ((Test-Path .env) -and -not (Test-Path "$out\.env")) { Copy-Item .env "$out\.env" }
Write-Host "`nBuilt: $out\SimpleSpeakerFeed.exe"
