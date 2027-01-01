@echo off
rem Build DeepSeekBalance.exe with mingw-w64 gcc (must be on PATH)
gcc -O2 -s -mwindows -municode -finput-charset=UTF-8 -o DeepSeekBalance.exe src\main.c -lwinhttp -lcrypt32 -lshell32 -luser32 -lgdi32 -ladvapi32
if %errorlevel%==0 echo Build OK: DeepSeekBalance.exe
pause
