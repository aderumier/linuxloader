@echo off
rem Rock Fever 5 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Rock Fever 5\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Rock Fever 5\game" > "%~dp0rf5-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0rf5-run.log"
