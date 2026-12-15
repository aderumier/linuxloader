@echo off
rem Tank Tank Tank: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Tank Tank Tank"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Tank Tank Tank" n_tank_release > "%~dp0tank-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0tank-run.log"
