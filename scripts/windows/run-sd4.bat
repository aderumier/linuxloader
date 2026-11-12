@echo off
rem Speed Driver 4 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Speed Driver 4\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Speed Driver 4\game" > "%~dp0sd4-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sd4-run.log"
