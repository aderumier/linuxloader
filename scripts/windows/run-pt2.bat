@echo off
rem Police Trainer 2: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Police Trainer 2"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Police Trainer 2" > "%~dp0pt2-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0pt2-run.log"
