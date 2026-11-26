@echo off
rem Builds module\build\subsdk9 (TotK VR code module) with devkitA64. Exports no symbols, so the
rem game's imports can never resolve to it; sysv hash table for the game's rtld.
setlocal
cd /d "%~dp0"
set GCC=C:\devkitPro\devkitA64\bin\aarch64-none-elf-gcc.exe
set ELF2NSO=C:\devkitPro\tools\bin\elf2nso.exe
if not exist build mkdir build
"%GCC%" -march=armv8-a+crc+crypto -mtune=cortex-a57 -O2 -Wall -Wextra -fPIC -fvisibility=hidden ^
  -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables ^
  -nostdlib -nostartfiles -shared ^
  -Wl,-T,module.ld -Wl,--hash-style=sysv -Wl,-init=totkvr_module_init -Wl,--build-id=sha1 ^
  -Wl,-z,text -Wl,-z,now -Wl,--no-undefined -Wl,--version-script=exports.map ^
  -Wl,-Map,build\subsdk9.map -o build\subsdk9.elf crt0.S hooks.S main.c || exit /b 1
"%ELF2NSO%" build\subsdk9.elf build\subsdk9 || exit /b 1
echo Built: %~dp0build\subsdk9
