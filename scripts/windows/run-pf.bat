@echo off
rem Panda Family (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Panda Family"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Panda Family" > "%~dp0pf-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pf-run.log"
