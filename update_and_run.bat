@echo off
setlocal
set "APP_DIR=%~dp0"

:: Self-elevate to Administrator if not already elevated
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Requesting Administrator privileges...
    powershell -NoProfile -Command "Start-Process '%~f0' -Verb RunAs"
    exit /b
)

echo ========================================================
echo Updating and Launching PowerConfigurator (Administrator)
echo ========================================================

echo Stopping running instances...
taskkill /f /im PowerConfigurator.exe >nul 2>&1
timeout /t 1 /nobreak >nul

if exist "%APP_DIR%build\bin\Release\PowerConfigurator.exe" (
    echo Copying latest compiled binary...
    copy /y "%APP_DIR%build\bin\Release\PowerConfigurator.exe" "%APP_DIR%PowerConfigurator.exe" >nul
)

if exist "%LOCALAPPDATA%\AlienFX Tools\LightFX\x64\LightFX.dll" (
    echo Syncing local LightFX.dll hardware driver...
    copy /y "%LOCALAPPDATA%\AlienFX Tools\LightFX\x64\LightFX.dll" "%APP_DIR%LightFX.dll" >nul
)

echo Starting PowerConfigurator...
start "" "%APP_DIR%PowerConfigurator.exe"
echo Done!
timeout /t 1 >nul
