@echo off
setlocal
cd /d "E:\Software\CPP-TERMINAL"

set "STRAT=%~1"
if "%STRAT%"=="" set "STRAT=micro_scalper"

set "SYM=%~2"
if "%SYM%"=="" set "SYM=EURUSD"

set "TF=%~3"
if "%TF%"=="" set "TF=M5"

set "SPACE=%~4"

if not exist "build\release-x64\bin\app_optimizer.exe" (
    echo [ERRORE] app_optimizer.exe non trovato. Compilare prima release-x64.
    exit /b 1
)

if "%SPACE%"=="" (
    "build\release-x64\bin\app_optimizer.exe" --strategy "%STRAT%" --symbol "%SYM%" --tf "%TF%" --mode auto --config "E:\Software\CPP-TERMINAL\config\app.json"
) else (
    "build\release-x64\bin\app_optimizer.exe" --strategy "%STRAT%" --symbol "%SYM%" --tf "%TF%" --space "%SPACE%" --mode auto --config "E:\Software\CPP-TERMINAL\config\app.json"
)
exit /b %ERRORLEVEL%
