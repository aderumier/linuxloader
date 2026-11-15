@echo off
rem Go Go Strike (Paokai): paths from this file's folder (%~dp0).
cd /d "%~dp0games\Go Go Strike"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Go Go Strike" > "%~dp0ggs-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0ggs-run.log"
