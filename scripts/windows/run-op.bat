@echo off
rem Ocean Party (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Ocean Party\game"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Ocean Party\game" > "%~dp0op-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0op-run.log"
