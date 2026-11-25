@echo off
rem Percussion Master 3 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Percussion Master 3\game\exe"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Percussion Master 3\game\exe" > "%~dp0pm3-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pm3-run.log"
