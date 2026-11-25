@echo off
rem MuziBox (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\MuziBox\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\MuziBox\game" > "%~dp0mb-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0mb-run.log"
