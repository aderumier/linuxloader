@echo off
rem Superbikes 3 (Unity's Windows player, started by linuxloader.exe): paths from this file's folder (%~dp0).
rem The game folder needs this release's sb3\fnfmega.exe and sb3win.dll in place of its own fnfmega.exe; its log is sb3win.log there.
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Super Bikes 3" > "%~dp0sb3-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sb3-run.log"
