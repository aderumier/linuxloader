@echo off
rem We Dancing Online 2 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\We Dancing Online 2"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\We Dancing Online 2" > "%~dp0wedo-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0wedo-run.log"
