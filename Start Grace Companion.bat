@echo off
setlocal
cd /d "%~dp0"

for /f "usebackq delims=" %%i in (`powershell -NoProfile -Command "(Get-NetIPAddress -AddressFamily IPv4 | Where-Object { $_.InterfaceAlias -notmatch 'Loopback|vEthernet' -and $_.IPAddress -notlike '169.254.*' } | Select-Object -First 1 -ExpandProperty IPAddress)"`) do set "LAN_IP=%%i"
if "%LAN_IP%"=="" set "LAN_IP=<your-PC-IP>"

echo ========================================================
echo   Grace Companion Hub
echo ========================================================
echo   Open Companion Dashboard:  http://localhost:8080
echo   Enter this IP in Grace:    %LAN_IP%
echo   Keep this window open while using YouTube Music,
echo   Spotify, or live voice.
echo ========================================================
echo.

if exist ".venv\Scripts\python.exe" (
    ".venv\Scripts\python.exe" relay\server.py
) else (
    python relay\server.py
)

pause
