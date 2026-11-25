@echo off
rem Demon Hunter (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Demon Hunter\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Demon Hunter\game" > "%~dp0demon-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0demon-run.log"
