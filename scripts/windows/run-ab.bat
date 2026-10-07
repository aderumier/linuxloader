@echo off
rem Angry Birds Arcade: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Angry Birds Arcade"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Angry Birds Arcade" > "%~dp0ab-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0ab-run.log"
