@echo off
rem Vibraphone (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Vibraphone"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Vibraphone" > "%~dp0vib-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0vib-run.log"
