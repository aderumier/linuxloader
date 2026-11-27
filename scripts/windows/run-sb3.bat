@echo off
rem Superbikes 3 (the dump's Unity Windows player, in the game's own folder): paths from this file's folder (%~dp0).
rem The game folder needs this release's sb3\fnfmega.exe and sb3win.dll in place of its own fnfmega.exe; its log is sb3win.log there.
"%~dp0games\Super Bikes 3\fnfmega.exe" -c "%~dp0linuxloader.ini"
echo exit=%errorlevel% > "%~dp0sb3-run.log"
