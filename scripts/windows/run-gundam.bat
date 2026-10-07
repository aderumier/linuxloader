@echo off
rem Mobile Suit Gundam: Bonds of the Battlefield: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Mobile Suit Gundam Bonds of the Battlefield"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Mobile Suit Gundam Bonds of the Battlefield" n_gun_station_rel_opt_es1 > "%~dp0gundam-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0gundam-run.log"
