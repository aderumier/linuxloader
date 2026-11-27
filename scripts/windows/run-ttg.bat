@echo off
rem Target: Terror Gold: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Target - Terror Gold"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Target - Terror Gold" > "%~dp0ttg-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0ttg-run.log"
