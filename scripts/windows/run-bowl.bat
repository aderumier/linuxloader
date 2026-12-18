@echo off
rem Rockin' Bowl-O-Rama (Cosmodog): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Rockin Bowl-O-Rama"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Rockin Bowl-O-Rama" > "%~dp0bowl-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0bowl-run.log"
