@echo off
rem Wangan Midnight Maximum Tune 3DX+: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Wangan Midnight Maximum Tune 3DX+"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Wangan Midnight Maximum Tune 3DX+" main > "%~dp0wmmt3dx-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0wmmt3dx-run.log"
