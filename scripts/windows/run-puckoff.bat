@echo off
rem Puck Off (Global VR): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Puck Off"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Puck Off" > "%~dp0puckoff-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0puckoff-run.log"
