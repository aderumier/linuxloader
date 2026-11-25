@echo off
rem Fish Hunter SKL 2 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Fish Hunter SKL 2\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Fish Hunter SKL 2\game" > "%~dp0fh2-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0fh2-run.log"
