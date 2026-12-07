@echo off
rem Sea Wolf: The Next Mission (Coastal, FreeBSD 6): paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Seawolf The Next Mission"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Seawolf The Next Mission" > "%~dp0seawolf-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0seawolf-run.log"
