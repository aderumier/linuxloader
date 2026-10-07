@echo off
rem Deal or No Deal Deluxe: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Deal or No Deal Deluxe"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Deal or No Deal Deluxe" > "%~dp0donddlx-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0donddlx-run.log"
