@echo off
rem Monopoly Arcade: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Monopoly Arcade"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Monopoly Arcade" > "%~dp0mono-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0mono-run.log"
