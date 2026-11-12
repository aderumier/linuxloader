@echo off
rem Speed Driver (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Speed Driver\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Speed Driver\game" > "%~dp0sd-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sd-run.log"
