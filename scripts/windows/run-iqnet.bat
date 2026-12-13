@echo off
rem IQnet (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\IQnet"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\IQnet" > "%~dp0iqnet-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0iqnet-run.log"
