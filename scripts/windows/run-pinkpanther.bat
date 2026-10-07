@echo off
rem Pink Panther Jewel Heist: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Pink Panther Jewel Heist"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Pink Panther Jewel Heist" > "%~dp0pinkpanther-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pinkpanther-run.log"
