@echo off
rem IQ Paradise Part 4 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\IQ Paradise Part 4"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\IQ Paradise Part 4" > "%~dp0iq4-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0iq4-run.log"
