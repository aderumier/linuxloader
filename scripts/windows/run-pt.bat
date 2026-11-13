@echo off
rem Power Truck (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Power Truck\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Power Truck\game" > "%~dp0pt-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pt-run.log"
