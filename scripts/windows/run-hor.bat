@echo off
rem Hero of Robots: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Hero of Robots\exe"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Hero of Robots\exe" > "%~dp0hor-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0hor-run.log"
