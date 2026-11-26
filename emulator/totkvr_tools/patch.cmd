@echo off
rem Stand-in for the POSIX patch tool (not installed on this PC): applies a patch from stdin with git.
"C:\devkitPro\msys2\usr\bin\git.exe" apply %* --ignore-whitespace -
