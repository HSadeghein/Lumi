<#
.SYNOPSIS
    Renders a fixed set of scenes headless and either saves them as the
    reference images or compares a new render against them.

.DESCRIPTION
    Each case is one TestSDL run with --frames --fixed-frame --hidden
    --screenshot plus the case's own flags, so the output is the same every
    run on one machine and build. Reference images are kept out of the repo
    (they depend on the GPU and driver): they live in -Dir, build/golden by
    default.

    pwsh scripts/golden.ps1 -Save              render into <Dir>/reference
    pwsh scripts/golden.ps1                    render into <Dir>/current and
                                               compare against reference
    pwsh scripts/golden.ps1 -Case shadows4     only the named case(s)

    A failed comparison leaves a diff PNG next to the current image. The
    tolerance is per channel, in 8-bit steps (see compare_images.py).
#>
param(
    [switch]$Save,
    [string]$Dir = '',
    [string[]]$Case = @(),
    [int]$Tolerance = 8,
    [double]$MaxBadPercent = 0.5
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Dir) { $Dir = Join-Path $root 'build/golden' }
$exe = Join-Path $root 'build/TestSDL.exe'

# name, frames, extra flags. Keep them short: the whole set should run in
# well under a minute.
$cases = @(
    @{ name = 'default';      frames = 120; flags = @() },
    @{ name = 'no_smoke';     frames = 120; flags = @('--no-smoke') },
    @{ name = 'shadows0';     frames = 60;  flags = @('--cascades', '0', '--no-smoke') },
    @{ name = 'shadows4';     frames = 60;  flags = @('--cascades', '4', '--no-smoke') },
    @{ name = 'tonemap_none'; frames = 60;  flags = @('--tonemap', 'none') },
    @{ name = 'punchy';       frames = 60;  flags = @('--look', 'punchy', '--exposure', '0.5') }
)
foreach ($v in 1..12) {
    $cases += @{ name = "view$v"; frames = 60; flags = @('--view', "$v") }
}

if ($Case.Count -gt 0) { $cases = $cases | Where-Object { $Case -contains $_.name } }

$out = Join-Path $Dir ($(if ($Save) { 'reference' } else { 'current' }))
New-Item -ItemType Directory -Force $out | Out-Null

$failed = 0
foreach ($c in $cases) {
    $png = Join-Path $out "$($c.name).png"
    $args = @('--frames', "$($c.frames)", '--fixed-frame', '--hidden',
              '--screenshot', $png) + $c.flags
    & $exe @args 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Write-Host ("FAIL  {0,-14} TestSDL exit code {1}" -f $c.name, $LASTEXITCODE) -ForegroundColor Red
        $failed++
        continue
    }
    if ($Save) {
        Write-Host ("SAVED {0}" -f $c.name)
        continue
    }
    $reference = Join-Path $Dir "reference/$($c.name).png"
    $line = python (Join-Path $PSScriptRoot 'compare_images.py') $reference $png `
        --tolerance $Tolerance --max-bad-percent $MaxBadPercent
    if ($LASTEXITCODE -eq 0) {
        Write-Host ("PASS  {0,-14} {1}" -f $c.name, $line) -ForegroundColor Green
    } else {
        Write-Host ("FAIL  {0,-14} {1}" -f $c.name, $line) -ForegroundColor Red
        $failed++
    }
}
exit $failed
