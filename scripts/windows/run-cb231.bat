@echo off
rem Cruis'n Blast with the 2.31 bonus cars (its image has bonus_cars.flag): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Cruis'n Blast (2.31 bonus cars)"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Cruis'n Blast (2.31 bonus cars)" > "%~dp0cb231-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0cb231-run.log"
