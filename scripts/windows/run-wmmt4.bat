@echo off
rem Wangan Midnight Maximum Tune 4: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Wangan Midnight Maximum Tune 4"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Wangan Midnight Maximum Tune 4" WMN4r > "%~dp0wmmt4-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0wmmt4-run.log"
