@echo off
rem Crossfire Maximum Paintball: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Crossfire Maximum Paintball"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Crossfire Maximum Paintball" > "%~dp0cf-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0cf-run.log"
