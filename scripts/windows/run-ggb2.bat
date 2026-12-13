@echo off
rem Go Go Ball 2 DX (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Go Go Ball 2 DX"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Go Go Ball 2 DX" > "%~dp0ggb2-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0ggb2-run.log"
