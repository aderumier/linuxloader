@echo off
rem Percussion Master Plus (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Percussion Master Plus"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Percussion Master Plus" > "%~dp0pmplus-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pmplus-run.log"
