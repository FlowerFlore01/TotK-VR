@echo off
rem TotK lite - play build. This folder is complete in itself: its own emulator, launcher and data folder
rem ("user" next to lichii.exe: settings, saves, mod files). It does not read or write any other copy.
setlocal
tasklist | find /i "lichii.exe" >nul && (echo Lichii is running - close it first. & pause & exit /b 1)
if not exist "%~dp0user\load" (echo This copy's data folder is missing. & pause & exit /b 1)
set EDEN_TOTKVR_STEREO=1
set EDEN_TOTKVR_STEREO_SKIP2=1
set EDEN_TOTKVR_STEREO_KEEP=1
set EDEN_TOTKVR_STEREO_PORT=1
cd /d "%~dp0"
start "" TotKVR_Launcher.exe
