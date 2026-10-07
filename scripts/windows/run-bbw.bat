@echo off
rem Big Buck World: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Big Buck World"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Big Buck World" > "%~dp0bbw-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0bbw-run.log"
