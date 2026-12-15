@echo off
rem Dead Heat Riders: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Dead Heat Riders"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Dead Heat Riders" a.elf > "%~dp0dhr-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0dhr-run.log"
