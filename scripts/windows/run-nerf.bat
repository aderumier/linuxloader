@echo off
rem Nerf Arcade (Unity's Windows player, started by linuxloader.exe): paths from this file's folder (%~dp0).
rem The game folder needs this release's nerf\Nerf.exe and nerfwin.dll; its log is nerfwin.log there.
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Nerf Arcade" > "%~dp0nerf-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0nerf-run.log"
