@echo off
rem Wangan Midnight Maximum Tune 5DX+: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Wangan Midnight Maximum Tune 5DX+"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Wangan Midnight Maximum Tune 5DX+" WMN5r > "%~dp0wmmt5dx-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0wmmt5dx-run.log"
