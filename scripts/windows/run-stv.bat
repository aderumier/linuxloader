@echo off
rem Star Trek Voyager: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Star Trek Voyager"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Star Trek Voyager" > "%~dp0stv-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0stv-run.log"
