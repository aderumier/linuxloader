@echo off
rem Big Buck Hunter Reloaded: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Big Buck Hunter Reloaded"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Big Buck Hunter Reloaded" > "%~dp0bbhr-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0bbhr-run.log"
