param(
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$BuildDirectory = (Join-Path $PSScriptRoot 'out/cmake-release'),
    [switch]$Test,
    [switch]$ProbeOnly,
    [switch]$Package
)
$ErrorActionPreference = 'Stop'
if ($ProbeOnly -and ($Package -or $Test)) { throw 'Use -ProbeOnly on its own.' }
$vswherePath = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (-not (Test-Path -LiteralPath $vswherePath)) { throw 'Install Microsoft C++ Build Tools with Desktop development with C++ first. See docs/BUILD.md.' }
$vsPath = & $vswherePath -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'The MSVC x64 compiler is missing. See docs/BUILD.md.' }
$devCmd = Join-Path $vsPath 'Common7/Tools/VsDevCmd.bat'
# Prefer a standalone checkout. VsDevCmd can set VCPKG_ROOT to its bundled copy.
if (-not $VcpkgRoot) {
    $integratedRoot = Join-Path $env:LOCALAPPDATA 'vcpkg/vcpkg.path.txt'
    $candidates = @(
        (Join-Path $PSScriptRoot '../vcpkg')
        if (Test-Path -LiteralPath $integratedRoot) { Get-Content -LiteralPath $integratedRoot -TotalCount 1 }
        if (Get-Command vcpkg.exe -ErrorAction SilentlyContinue) { Split-Path (Get-Command vcpkg.exe).Source }
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath (Join-Path $candidate 'vcpkg.exe'))) {
            $VcpkgRoot = $candidate
            break
        }
    }
}
# Import the tool environment into this process only. Do not change system settings.
$env:PATH = "$(Split-Path $vswherePath);$env:PATH"
$toolEnvironment = & $env:ComSpec /d /c "call `"$devCmd`" -arch=x64 -host_arch=x64 -no_logo >nul && set"
if ($LASTEXITCODE -ne 0) { throw 'Could not prepare the compiler environment.' }
foreach ($line in $toolEnvironment) {
    if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process') }
}
$cmakeRoot = Join-Path $vsPath 'Common7/IDE/CommonExtensions/Microsoft/CMake'
$cmake = Join-Path $cmakeRoot 'CMake/bin/cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) {
    $command = Get-Command cmake -ErrorAction SilentlyContinue
    if (-not $command) { throw 'Install C++ CMake tools for Windows in the Build Tools installer.' }
    $cmake = $command.Source
}
$ninjaDirectory = Join-Path $cmakeRoot 'Ninja'
if (Test-Path -LiteralPath $ninjaDirectory) { $env:PATH = "$ninjaDirectory;$env:PATH" }
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) { throw 'Ninja is missing. Install C++ CMake tools for Windows.' }
if (-not $VcpkgRoot) { throw 'Set VCPKG_ROOT or pass -VcpkgRoot. See docs/BUILD.md for vcpkg setup.' }
$toolchain = Join-Path $VcpkgRoot 'scripts/buildsystems/vcpkg.cmake'
if (-not (Test-Path -LiteralPath $toolchain)) { throw 'Pass -VcpkgRoot with the path to vcpkg. See docs/BUILD.md.' }
$toolchain = (Resolve-Path -LiteralPath $toolchain).Path.Replace('\', '/')
$testing = if ($Test -or $ProbeOnly) { 'ON' } else { 'OFF' }
$configureArgs = @(
    '-S', $PSScriptRoot, '-B', $BuildDirectory, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DVCPKG_TARGET_TRIPLET=x64-windows-static', "-DBUILD_TESTING=$testing"
)
# CMake selects the toolchain on the first configuration of each build tree.
$cache = Join-Path $BuildDirectory 'CMakeCache.txt'
$cachedToolchain = if (Test-Path -LiteralPath $cache) {
    Select-String -LiteralPath $cache -Pattern '^CMAKE_TOOLCHAIN_FILE:[^=]+=(.+)$'
}
if (-not $cachedToolchain) {
    $configureArgs += "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=$toolchain"
} elseif ($cachedToolchain.Matches[0].Groups[1].Value.Replace('\', '/') -ne $toolchain) {
    throw 'This build folder uses another toolchain. Pass -BuildDirectory with a new folder for this vcpkg checkout.'
}
& $cmake @configureArgs
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
$buildArgs = @('--build', $BuildDirectory, '--parallel')
if ($ProbeOnly) { $buildArgs += @('--target', 'RawInputProbe') }
& $cmake @buildArgs
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
if ($Test -or $ProbeOnly) {
    $testArgs = @('--test-dir', $BuildDirectory, '--output-on-failure', '--no-tests=error')
    if ($ProbeOnly) { $testArgs += @('-R', '^probe-') }
    & (Join-Path (Split-Path $cmake) 'ctest.exe') @testArgs
    if ($LASTEXITCODE -ne 0) { throw 'Regression checks failed.' }
}
if ($Package) {
    & $cmake --build $BuildDirectory --target package
    if ($LASTEXITCODE -ne 0) { throw 'Packaging failed.' }
}
$executable = if ($ProbeOnly) { 'RawInputProbe.exe' } else { 'RLA.exe' }
Write-Host "Built: $(Join-Path $BuildDirectory $executable)"
