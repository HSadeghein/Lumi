@echo off
setlocal

if "%~1"=="" (
    echo Usage: FixCompileCommands.bat ^<path_to_compile_commands.json^>
    exit /b 1
)

set "INPUT=%~1"

if not exist "%INPUT%" (
    echo Error: File not found: %INPUT%
    exit /b 1
)

powershell -NoProfile -Command "$f = '%INPUT%'; $c = Get-Content -Raw -LiteralPath $f; if ($c -match '\\\\') { $c = [regex]::Replace($c, '([A-Z]):\\\\', { param($m) $m.Value.ToLower() }); $c = $c -replace '\\\\', '/'; Write-Host 'Converted backslashes and lowercased drive letters.' } else { $c = [regex]::Replace($c, '([A-Z]):/', { param($m) $m.Value.ToLower() }); Write-Host 'Already uses forward slashes. Lowercased drive letters only.' }; Set-Content -NoNewline -LiteralPath $f -Value $c; Write-Host 'Done: %INPUT%'"

endlocal
