@echo off
rem Galaga Assault: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Galaga Assault"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Galaga Assault" > "%~dp0galaga-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0galaga-run.log"
