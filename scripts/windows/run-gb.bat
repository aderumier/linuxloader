@echo off
rem Ghostbusters Arcade: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Ghostbusters Arcade"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Ghostbusters Arcade" > "%~dp0gb-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0gb-run.log"
