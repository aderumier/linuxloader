@echo off
rem Scratch (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Scratch\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Scratch\game" > "%~dp0scratch-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0scratch-run.log"
