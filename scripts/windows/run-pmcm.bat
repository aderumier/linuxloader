@echo off
rem Pac-Man Chomp Mania: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Pac-Man Chomp Mania"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Pac-Man Chomp Mania" > "%~dp0pmcm-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pmcm-run.log"
