@echo off
rem Percussion Master 2008 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Percussion Master 2008\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Percussion Master 2008\game" > "%~dp0pm2008-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pm2008-run.log"
