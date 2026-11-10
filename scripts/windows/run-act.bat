@echo off
rem The Act (Cecropia): paths from this file's folder (%~dp0). It starts in decaf\bin.
cd /d "%~dp0games\The Act\decaf\bin"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\The Act\decaf\bin" > "%~dp0act-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0act-run.log"
