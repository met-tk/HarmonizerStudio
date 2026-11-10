@echo off
setlocal
cd /d "%~dp0"

set "EXE_PATH="
if exist "build\HarmonizerStudio_artefacts\Release\Harmonizer Studio.exe" (
    set "EXE_PATH=build\HarmonizerStudio_artefacts\Release\Harmonizer Studio.exe"
) else if exist "build\HarmonizerStudio_artefacts\RelWithDebInfo\Harmonizer Studio.exe" (
    set "EXE_PATH=build\HarmonizerStudio_artefacts\RelWithDebInfo\Harmonizer Studio.exe"
) else if exist "build\HarmonizerStudio_artefacts\Debug\Harmonizer Studio.exe" (
    set "EXE_PATH=build\HarmonizerStudio_artefacts\Debug\Harmonizer Studio.exe"
)

if not defined EXE_PATH (
    echo [ERROR] Harmonizer Studio is not built. Please run build.bat first.
    exit /b 1
)

if /i "%~1"=="--print-exe" (
    echo %EXE_PATH%
    exit /b 0
)

if "%~1"=="" (
    start "" "%EXE_PATH%"
) else (
    "%EXE_PATH%" %*
)
