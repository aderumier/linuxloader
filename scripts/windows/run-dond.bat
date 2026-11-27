@echo off
rem Deal or No Deal: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Deal or No Deal"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Deal or No Deal" > "%~dp0dond-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0dond-run.log"
