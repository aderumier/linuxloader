@echo off
rem America's Army (Global VR): paths from this file's folder (%~dp0). It starts in System.
cd /d "%~dp0games\America's Army\System"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\America's Army\System" > "%~dp0army-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0army-run.log"
