@echo off
title WinLite batch demo
echo ===============================
echo   WinLite batch file demo
echo ===============================
set NAME=PicoOS
echo Running on %NAME%
set /a TOTAL=6*7
echo 6 x 7 = %TOTAL%
for %%i in (one two three) do echo Item: %%i
if exist winlite-test.txt (echo winlite-test.txt exists) else (echo winlite-test.txt not found yet)
call :greet World
echo Starting dlltest.exe from the batch file...
dlltest.exe
echo Exit code: %ERRORLEVEL%
pause
goto :eof
:greet
echo Hello, %1! (from a batch subroutine)
goto :eof
