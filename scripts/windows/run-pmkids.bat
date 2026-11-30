@echo off
rem Percussion Master Kids (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Percussion Master Kids"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Percussion Master Kids" > "%~dp0pmkids-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pmkids-run.log"
