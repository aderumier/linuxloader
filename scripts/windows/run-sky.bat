@echo off
rem Skycurser (Byoyoyo): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Skycurser"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Skycurser" > "%~dp0sky-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sky-run.log"
