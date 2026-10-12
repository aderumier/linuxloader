@echo off
rem Tux Racer: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Tux Racer"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Tux Racer" > "%~dp0tux-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0tux-run.log"
