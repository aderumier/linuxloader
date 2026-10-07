@echo off
rem Terminator Salvation: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Terminator Salvation"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Terminator Salvation" > "%~dp0t4-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0t4-run.log"
