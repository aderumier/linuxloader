@echo off
rem Doodle Jump: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Doodle Jump"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Doodle Jump" > "%~dp0dj-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0dj-run.log"
