@echo off
rem Counter Strike NEO: paths from this file's folder (%~dp0). F5/F6 coins, F4 card,
rem F2 test, F3 service, F7 console, Esc quits.
cd /d "%~dp0games\Counter Strike NEO\csneo2\linux"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Counter Strike NEO\csneo2\linux" hlds_amd > "%~dp0csneo-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0csneo-run.log"
