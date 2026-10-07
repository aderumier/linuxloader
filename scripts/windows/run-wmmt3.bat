@echo off
rem Wangan Midnight Maximum Tune 3: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Wangan Midnight Maximum Tune 3"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Wangan Midnight Maximum Tune 3" main > "%~dp0wmmt3-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0wmmt3-run.log"
