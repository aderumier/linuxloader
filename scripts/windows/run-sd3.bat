@echo off
rem Speed Driver 3 (IGS): paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Speed Driver 3\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Speed Driver 3\game" > "%~dp0sd3-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sd3-run.log"
