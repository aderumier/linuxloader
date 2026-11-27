@echo off
rem Big Buck Hunter Pro: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Big Buck Hunter Pro"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Big Buck Hunter Pro" > "%~dp0bbhpro-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0bbhpro-run.log"
