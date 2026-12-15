@echo off
rem Nirin: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Nirin"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Nirin" a.elf > "%~dp0nirin-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0nirin-run.log"
