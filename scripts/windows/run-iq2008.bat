@echo off
rem IQ Paradise 2008 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\IQ Paradise 2008"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\IQ Paradise 2008" > "%~dp0iq2008-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0iq2008-run.log"
