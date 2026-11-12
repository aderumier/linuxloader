@echo off
rem Speed Rider 2 (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Speed Rider 2\game\bin_linux"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Speed Rider 2\game\bin_linux" > "%~dp0sr2-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sr2-run.log"
