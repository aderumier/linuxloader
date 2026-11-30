@echo off
rem Percussion Master (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Percussion Master"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Percussion Master" > "%~dp0pm1-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pm1-run.log"
