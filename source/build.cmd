@echo off
rem TotK lite (play build): builds TotKVR_Layer.dll and TotKVR_Launcher.exe into build\ (Release) from this folder only.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DFETCHCONTENT_SOURCE_DIR_VULKANHEADERS=%~dp0deps\vulkanheaders-src -DFETCHCONTENT_SOURCE_DIR_OPENXRSDK=%~dp0deps\openxrsdk-src || exit /b 1
cmake --build build || exit /b 1
echo.
echo Built: %~dp0build\TotKVR_Launcher.exe
