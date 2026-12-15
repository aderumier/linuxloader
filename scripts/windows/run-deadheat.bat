@echo off
rem Dead Heat: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Dead Heat"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Dead Heat" a.elf > "%~dp0deadheat-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0deadheat-run.log"
