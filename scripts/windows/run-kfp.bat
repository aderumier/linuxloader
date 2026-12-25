@echo off
rem Kung Fu Panda: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Kung Fu Panda"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Kung Fu Panda" > "%~dp0kfp-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0kfp-run.log"
