@echo off
rem Marvel Contest of Champions (Unity's Windows player, started by linuxloader.exe): paths from this file's folder (%~dp0).
rem The game folder needs its Windows files first (tools/mcoc-add-windows.sh); its log is mcocwin.log there.
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Marvel Contest of Champions" > "%~dp0mcoc-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0mcoc-run.log"
