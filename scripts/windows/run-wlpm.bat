@echo off
rem World's Largest Pac-Man: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\World's Largest Pac-Man"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\World's Largest Pac-Man" > "%~dp0wlpm-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0wlpm-run.log"
