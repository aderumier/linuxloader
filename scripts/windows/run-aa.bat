@echo off
rem Aliens Armageddon: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Aliens Armageddon"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Aliens Armageddon" > "%~dp0aa-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0aa-run.log"
