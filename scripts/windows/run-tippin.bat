@echo off
rem Tippin' Bloks: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Tippin Bloks"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Tippin Bloks" > "%~dp0tippin-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0tippin-run.log"
