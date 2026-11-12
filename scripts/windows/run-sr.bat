@echo off
rem Speed Rider (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Speed Rider\bin_linux"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Speed Rider\bin_linux" > "%~dp0sr-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sr-run.log"
