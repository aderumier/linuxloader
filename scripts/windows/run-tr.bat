@echo off
rem Temple Run (Coastal, FreeBSD 9.1): paths from this file's folder (%~dp0), wherever linuxloader is.
rem Its cabinet's monitor stands on its side: the picture turned upright (cw, or empty to leave it).
set FBSD_ROTATE=ccw
cd /d "%~dp0games\Temple Run"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Temple Run" > "%~dp0tr-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0tr-run.log"
