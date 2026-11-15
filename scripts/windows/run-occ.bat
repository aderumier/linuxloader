@echo off
rem Orange County Choppers Pinball (IT): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Orange County Choppers Pinball"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Orange County Choppers Pinball" > "%~dp0occ-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0occ-run.log"
