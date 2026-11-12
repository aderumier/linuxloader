@echo off
rem Speed Driver 2 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Speed Driver 2"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Speed Driver 2" > "%~dp0sd2-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sd2-run.log"
