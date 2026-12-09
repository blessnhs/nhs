@echo off
setlocal
powershell.exe -NoProfile -Command ^
    "$ErrorActionPreference = 'Stop';" ^
    "$workspace = Join-Path 'C:\Users\nhs\Documents\ChatGPT' (-join ([char]0xC77C, [char]0xBC18));" ^
    "$installerDir = Join-Path $workspace 'JGOS-Boot-Diagnostics';" ^
    "$installerScript = Join-Path $installerDir 'install-usb-port-enable.ps1';" ^
    "if (-not (Test-Path -LiteralPath $installerScript -PathType Leaf)) { throw ('USB installer script was not found: ' + $installerScript) };" ^
    "Write-Host '[1/2] Building JG OS in WSL Ubuntu-24.04...';" ^
    "& wsl.exe --distribution Ubuntu-24.04 --cd /mnt/c/work/nhs/nhs/JG_Pretty/os --exec make -f makefile.uefi;" ^
    "if ($LASTEXITCODE -ne 0) { Write-Host ('JG OS build failed (exit ' + $LASTEXITCODE + ').'); exit $LASTEXITCODE };" ^
    "Write-Host '[2/2] Installing the built kernel to USB...';" ^
    "Copy-Item -LiteralPath 'C:\work\nhs\nhs\JG_Pretty\os\Kernel\64bit\Kernel64.bin' -Destination (Join-Path $installerDir 'Kernel64.bin') -Force;" ^
    "& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $installerScript; exit $LASTEXITCODE"
set "JGOS_EXIT_CODE=%ERRORLEVEL%"
pause
exit /b %JGOS_EXIT_CODE%
