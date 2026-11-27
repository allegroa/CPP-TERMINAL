@echo off
title CPP-TERMINAL Launcher
cd /d "E:\Software\CPP-TERMINAL"

:: Controlla se un'istanza precedente e' rimasta bloccata in background
tasklist /FI "IMAGENAME eq app_gui.exe" 2>NUL | find /I /N "app_gui.exe">NUL
if "%ERRORLEVEL%"=="0" (
    echo [INFO] Chiusura istanza app_gui.exe precedente bloccata...
    taskkill /F /IM app_gui.exe >NUL 2>&1
    timeout /t 1 /nobreak >NUL
)

echo [OK] Avvio interfaccia CPP-TERMINAL...
start "" "E:\Software\CPP-TERMINAL\build\release-x64\bin\app_gui.exe" --config "E:\Software\CPP-TERMINAL\config\app.json"
exit
