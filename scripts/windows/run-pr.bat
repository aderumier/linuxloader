@echo off
rem Pirate Revenge (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Pirate Revenge"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Pirate Revenge" > "%~dp0pr-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pr-run.log"
