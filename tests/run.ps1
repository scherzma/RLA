param(
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '../out/cmake-release')
)
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot/../build.ps1" -VcpkgRoot $VcpkgRoot -BuildDirectory $BuildDirectory -Test

# Keep the existing command line for targeted recordings and soak tests.
$destination = Join-Path $PSScriptRoot '../x64/Regression'
New-Item -ItemType Directory -Force -Path $destination | Out-Null
Copy-Item -LiteralPath (Join-Path $BuildDirectory 'RLARegression.exe') -Destination (Join-Path $destination 'Regression.exe')
