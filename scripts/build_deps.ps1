<#
.SYNOPSIS
    Builds and installs the dependencies that are too expensive to configure on
    every build.

.DESCRIPTION
    SDL3 (with Vulkan support, for the renderer's surface) is configured and
    built here, in its own CMake tree, and installed into third_party/.

    The main project then finds it with find_package, so its own configure step
    never walks SDL's CMakeLists. That is the whole point of the split: SDL3's
    CONFIGURE_DEPENDS glob made CMake re-run on essentially every build.

    Re-run this after editing deps/CMakeLists.txt or bumping a dependency
    version. Rebuilds are incremental, so a second run is cheap.

.EXAMPLE
    pwsh -File scripts/build_deps.ps1
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release', 'RelWithDebInfo', 'MinSizeRel')]
    [string]$Config = 'Debug',

    # Kept out of the source tree by .gitignore.
    [string]$BuildDir = (Join-Path $PSScriptRoot '..\deps-build'),

    # Where find_package in the main project looks. Override with
    # -DCMAKE_PREFIX_PATH or -DLUMI_DEPS_PREFIX if you move it.
    [string]$InstallDir = (Join-Path $PSScriptRoot '..\third_party'),

    # Optional generator override, e.g. -Generator Ninja. Left unset, CMake picks
    # its platform default.
    [string]$Generator
)

$ErrorActionPreference = 'Stop'

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    throw "cmake was not found on PATH."
}

$sourceDir = (Resolve-Path (Join-Path $PSScriptRoot '..\deps')).Path
$BuildDir = [System.IO.Path]::GetFullPath($BuildDir)
$InstallDir = [System.IO.Path]::GetFullPath($InstallDir)

Write-Host "Dependencies : $sourceDir" -ForegroundColor Cyan
Write-Host "Build dir    : $BuildDir" -ForegroundColor Cyan
Write-Host "Install dir  : $InstallDir" -ForegroundColor Cyan
Write-Host "Configuration: $Config" -ForegroundColor Cyan

$configureArgs = @(
    '-S', $sourceDir
    '-B', $BuildDir
    "-DCMAKE_BUILD_TYPE=$Config"
    "-DCMAKE_INSTALL_PREFIX=$InstallDir"
)
if ($Generator) {
    $configureArgs += @('-G', $Generator)
}

Write-Host "`nConfiguring dependencies..." -ForegroundColor Cyan
& $cmake @configureArgs
if ($LASTEXITCODE -ne 0) { throw "Dependency configure failed (exit $LASTEXITCODE)" }

Write-Host "`nBuilding dependencies..." -ForegroundColor Cyan
& $cmake --build $BuildDir --config $Config --parallel
if ($LASTEXITCODE -ne 0) { throw "Dependency build failed (exit $LASTEXITCODE)" }

Write-Host "`nInstalling dependencies..." -ForegroundColor Cyan
& $cmake --install $BuildDir --config $Config
if ($LASTEXITCODE -ne 0) { throw "Dependency install failed (exit $LASTEXITCODE)" }

Write-Host "`nDependencies installed in $InstallDir" -ForegroundColor Green
Write-Host "Reconfigure the main project (build/) to pick them up." -ForegroundColor Green
