@echo off
setlocal EnableExtensions
title Grace Companion Hub

set "SCRIPT_DIR=%~dp0"
if "%SCRIPT_DIR:~-1%"=="\" set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"

if exist "%SCRIPT_DIR%\relay\server.py" (
    set "APP_DIR=%SCRIPT_DIR%"
) else (
    set "APP_DIR=%LOCALAPPDATA%\GraceCompanion"
)

for /f "usebackq delims=" %%i in (`powershell -NoProfile -Command "try { (Get-NetIPAddress -AddressFamily IPv4 | Where-Object { $_.InterfaceAlias -notmatch 'Loopback|vEthernet' -and $_.IPAddress -notlike '169.254.*' } | Select-Object -First 1 -ExpandProperty IPAddress) } catch {}" 2^>nul`) do set "LAN_IP=%%i"
if "%LAN_IP%"=="" set "LAN_IP=your-PC-IP"

powershell -NoProfile -Command "try { $r = Invoke-WebRequest -Uri 'http://127.0.0.1:8080/api/status' -UseBasicParsing -TimeoutSec 1; exit 0 } catch { exit 1 }" >nul 2>&1
if errorlevel 1 goto :check_install
echo ========================================================
echo   Grace Companion Hub is already running!
echo ========================================================
echo   Opening Dashboard:         http://localhost:8080
echo   This PC's LAN IP:          %LAN_IP%
echo   Use Auto-Find Grace or enter Grace's IP in the Dashboard
echo ========================================================
start "" "http://localhost:8080"
timeout /t 3 >nul
exit /b 0

:check_install
if not exist "%APP_DIR%\relay\server.py" goto :download_relay
if /i "%APP_DIR%"=="%LOCALAPPDATA%\GraceCompanion" goto :update_relay
goto :after_sync

:download_relay
echo ========================================================
echo   First-Time Setup: Grace Companion
echo ========================================================
echo [###.........] 25%%  Downloading Grace Companion from GitHub...
if not exist "%APP_DIR%" mkdir "%APP_DIR%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$zip = Join-Path $env:TEMP 'grace_companion.zip'; $tmp = Join-Path $env:TEMP 'grace_companion_extract'; if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }; Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/ETPN/Grace/archive/refs/heads/main.zip' -OutFile $zip; Expand-Archive -Path $zip -DestinationPath $tmp -Force; $root = (Get-ChildItem $tmp -Directory | Select-Object -First 1).FullName; $src = Join-Path $root 'relay'; $dst = Join-Path $env:LOCALAPPDATA 'GraceCompanion\relay'; if (-not (Test-Path $dst)) { New-Item -ItemType Directory -Path $dst -Force | Out-Null }; Copy-Item -Path (Join-Path $src '*') -Destination $dst -Recurse -Force; Remove-Item $zip -Force -ErrorAction SilentlyContinue; Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue"
if not exist "%APP_DIR%\relay\server.py" (
    echo.
    echo [ERROR] Could not download Grace Companion. Check your internet connection and try again.
    pause
    exit /b 1
)
goto :after_sync

:update_relay
echo Checking for Grace Companion updates...
powershell -NoProfile -ExecutionPolicy Bypass -Command "try { $zip = Join-Path $env:TEMP 'grace_companion.zip'; $tmp = Join-Path $env:TEMP 'grace_companion_extract'; if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }; $ts = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds(); Invoke-WebRequest -UseBasicParsing -TimeoutSec 20 -Uri ('https://github.com/ETPN/Grace/archive/refs/heads/main.zip?ts=' + $ts) -OutFile $zip; Expand-Archive -Path $zip -DestinationPath $tmp -Force; $root = (Get-ChildItem $tmp -Directory | Select-Object -First 1).FullName; $src = Join-Path $root 'relay'; $dst = Join-Path $env:LOCALAPPDATA 'GraceCompanion\relay'; if (-not (Test-Path $dst)) { New-Item -ItemType Directory -Path $dst -Force | Out-Null }; Copy-Item -Path (Join-Path $src '*') -Destination $dst -Recurse -Force; Remove-Item $zip -Force -ErrorAction SilentlyContinue; Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue; Write-Host 'Updated Grace Companion to latest version.' } catch { Write-Host '[WARN] Could not check for updates; starting installed version.' }"
goto :after_sync

:after_sync

set "PY_EXE="
set "PY_ARGS="
py -3 -c "import sys" >nul 2>&1
if not errorlevel 1 (
    set "PY_EXE=py"
    set "PY_ARGS=-3"
)
if not defined PY_EXE (
    python -c "import sys" >nul 2>&1
    if not errorlevel 1 set "PY_EXE=python"
)

if not defined PY_EXE (
    echo ========================================================
    echo   Python 3 is required. Installing automatically...
    echo ========================================================
    where winget >nul 2>&1
    if not errorlevel 1 (
        winget install -e --id Python.Python.3.12 --accept-package-agreements --accept-source-agreements
    )
)

if not defined PY_EXE (
    py -3 -c "import sys" >nul 2>&1
    if not errorlevel 1 (
        set "PY_EXE=py"
        set "PY_ARGS=-3"
    )
)
if not defined PY_EXE if exist "%LOCALAPPDATA%\Programs\Python\Launcher\py.exe" (
    set "PY_EXE=%LOCALAPPDATA%\Programs\Python\Launcher\py.exe"
    set "PY_ARGS=-3"
)
if not defined PY_EXE if exist "%LOCALAPPDATA%\Programs\Python\Python312\python.exe" (
    set "PY_EXE=%LOCALAPPDATA%\Programs\Python\Python312\python.exe"
)

if not defined PY_EXE (
    echo.
    echo [ERROR] Python 3 was not found. Please install it from https://www.python.org/downloads/
    echo         ^(Check "Add python.exe to PATH"^) and then run this file again.
    pause
    exit /b 1
)

if not exist "%APP_DIR%\.venv\Scripts\python.exe" (
    echo [######......] 50%%  Creating local Python environment...
    "%PY_EXE%" %PY_ARGS% -m venv "%APP_DIR%\.venv"
    if errorlevel 1 (
        echo [ERROR] Failed to create virtual environment in "%APP_DIR%\.venv".
        pause
        exit /b 1
    )
)

set "REQ_HASH="
for /f "usebackq delims=" %%h in (`powershell -NoProfile -Command "try { (Get-FileHash -LiteralPath '%APP_DIR%\relay\requirements.txt' -Algorithm SHA256).Hash } catch {}" 2^>nul`) do set "REQ_HASH=%%h"
if not defined REQ_HASH set "REQ_HASH=fallback"
set "CUR_HASH="
if exist "%APP_DIR%\.venv\.grace_deps_ok" set /p CUR_HASH=<"%APP_DIR%\.venv\.grace_deps_ok"

if /i not "%CUR_HASH%"=="%REQ_HASH%" (
    echo [#########...] 75%%  Installing packages ^(one-time setup^)...
    "%APP_DIR%\.venv\Scripts\python.exe" -m pip install --disable-pip-version-check --progress-bar on -r "%APP_DIR%\relay\requirements.txt"
    if errorlevel 1 (
        echo [ERROR] Failed to install dependencies. Check your internet connection and try again.
        pause
        exit /b 1
    )
    >"%APP_DIR%\.venv\.grace_deps_ok" echo %REQ_HASH%
)

echo ========================================================
echo   Grace Companion Hub
echo ========================================================
echo   Open Companion Dashboard:  http://localhost:8080
echo   This PC's LAN IP:          %LAN_IP%
echo   Use Auto-Find Grace or enter Grace's IP in the Dashboard to pair
echo   Keep this window open while using YouTube Music,
echo   Spotify, or live voice.
echo ========================================================
echo.

echo [############] 100%% Starting Grace Companion Hub...
echo.
cd /d "%APP_DIR%"
start "" /b powershell -NoProfile -Command "Start-Sleep 2; Start-Process 'http://localhost:8080'"
"%APP_DIR%\.venv\Scripts\python.exe" "%APP_DIR%\relay\server.py"
if errorlevel 1 (
    echo.
    echo [ERROR] Grace Companion Hub exited with an error.
)
pause
