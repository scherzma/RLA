param(
    [ValidatePattern('^[A-Za-z0-9_-]+$')][string]$OutputFolder = 'RawInputProbe',
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '../../out/cmake-release')
)
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot/../../build.ps1" -VcpkgRoot $VcpkgRoot -BuildDirectory $BuildDirectory -ProbeOnly

# The trace helpers expect this path. Copy only after the self-tests pass.
$destination = Join-Path $PSScriptRoot "../../x64/$OutputFolder"
New-Item -ItemType Directory -Force -Path $destination | Out-Null
Copy-Item -LiteralPath (Join-Path $BuildDirectory 'RawInputProbe.exe') -Destination $destination
Write-Host "Probe ready in $destination"
