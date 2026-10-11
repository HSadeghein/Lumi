<#
.SYNOPSIS
    The one command that says whether the engine is in a good state: build,
    unit tests, layer rules, lint, formatting, and a headless smoke run.

.DESCRIPTION
    Run it before finishing any change (CLAUDE.md asks agents to). Each step
    prints PASS/FAIL and the script exits non-zero if any failed. It sets up
    the MSVC environment itself, so it works from a plain terminal.

    pwsh scripts/check.ps1            build + test + lint + format + smoke
    pwsh scripts/check.ps1 -Fix       apply clang-format first, then check
    pwsh scripts/check.ps1 -Fast      skip lint and the smoke run

.PARAMETER Fix
    Reformat src/ and tests/ with .clang-format before checking.
.PARAMETER Fast
    Only build, unit tests and layer check: the inner-loop subset.
#>
param(
    [switch]$Fix,
    [switch]$Fast
)

$ErrorActionPreference = 'Stop'
$root  = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build'
Set-Location $root

$results = [ordered]@{}
function Step([string]$name, [scriptblock]$body) {
    Write-Host "`n== $name ==" -ForegroundColor Cyan
    try {
        & $body
        $ok = $LASTEXITCODE -eq 0 -or $null -eq $LASTEXITCODE
    } catch {
        Write-Host $_ -ForegroundColor Red
        $ok = $false
    }
    $results[$name] = $ok
    $global:LASTEXITCODE = 0
}

# ---- MSVC environment ------------------------------------------------------
# cl.exe needs INCLUDE/LIB from vcvars64.bat. Import them into this process
# once, unless the caller already runs inside a developer shell.
if (-not $env:VCToolsInstallDir) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath
    if (-not $vs) { throw 'Visual Studio with the C++ tools was not found.' }
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($matches[1], $matches[2])
        }
    }
}

function Find-Llvm([string]$tool) {
    $found = Get-Command $tool -ErrorAction SilentlyContinue
    if ($found) { return $found.Source }
    $scoop = Join-Path $HOME "scoop\apps\llvm\current\bin\$tool.exe"
    if (Test-Path $scoop) { return $scoop }
    return $null
}

$sources = Get-ChildItem -Recurse -File -Path src, tests -Include *.cpp, *.hpp, *.h |
    ForEach-Object FullName

# ---- Steps -----------------------------------------------------------------
if ($Fix) {
    Step 'format (fix)' {
        $clang_format = Find-Llvm 'clang-format'
        if (-not $clang_format) { throw 'clang-format not found' }
        & $clang_format -i @sources
    }
}

Step 'configure' {
    if (-not (Test-Path (Join-Path $build 'build.ninja'))) {
        cmake -S . -B build -G Ninja
    }
}

Step 'build' { cmake --build build }

Step 'tests' { ctest --test-dir build --output-on-failure }

if (-not $Fast) {
    Step 'lint' { python scripts/run_tidy.py --all }

    Step 'format' {
        $clang_format = Find-Llvm 'clang-format'
        if (-not $clang_format) { throw 'clang-format not found' }
        & $clang_format --dry-run --Werror @sources
    }

    # The real game, headless, under the Vulkan validation layer with
    # synchronization validation: proves startup, shader compilation, a frame
    # of every pass, correct barriers and a clean shutdown. Any validation
    # error makes the run exit with code 4. The screenshot is left for
    # inspection.
    Step 'smoke run' {
        $shot = Join-Path $build 'smoke.png'
        & (Join-Path $build 'TestSDL.exe') --frames 30 --fixed-frame --hidden `
            --validate --screenshot $shot 2>&1 | Out-Null
        if ($LASTEXITCODE -eq 0) { Write-Host "screenshot: $shot" }
    }

    # Every scripts/golden.ps1 case against the reference images, when this
    # machine has saved some (pwsh scripts/golden.ps1 -Save). They depend on
    # the GPU and driver, so they live in build/, not in the repo.
    if (Test-Path (Join-Path $build 'golden/reference')) {
        Step 'golden images' { pwsh -NoProfile -File (Join-Path $PSScriptRoot 'golden.ps1') }
    }
}

# ---- Summary ---------------------------------------------------------------
Write-Host "`n== summary ==" -ForegroundColor Cyan
$failed = 0
foreach ($entry in $results.GetEnumerator()) {
    if ($entry.Value) {
        Write-Host ("PASS  " + $entry.Key) -ForegroundColor Green
    } else {
        Write-Host ("FAIL  " + $entry.Key) -ForegroundColor Red
        $failed++
    }
}
exit $failed
