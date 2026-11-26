@echo off
rem TotK lite (play build) copy of Lichii build 341 (GPU thread split unlocked for Switch 1 titles). Usage: totkvr_build.cmd [configure|build]
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
set "PATH=%PATH%;%~dp0totkvr_tools"
cd /d "%~dp0"
if "%1"=="build" goto build
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLICHII_TESTS=OFF -DLICHII_USE_BUNDLED_QT=OFF -DQt6_DIR=C:/Users/Owner/Downloads/lichii-qt/6.8.3/msvc2022_64/lib/cmake/Qt6 -DLICHII_ROOM=OFF -DENABLE_WEB_SERVICE=OFF -DPATCH_EXE=C:/Users/Owner/Downloads/totk-lite-src/emulator/totkvr_tools/patch.cmd > totkvr_configure.log 2>&1
echo configure exit %errorlevel%
if "%1"=="configure" exit /b %errorlevel%
:build
cmake --build build > totkvr_build.log 2>&1
echo build exit %errorlevel%
