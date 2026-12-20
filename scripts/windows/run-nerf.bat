@echo off
rem Nerf Arcade (Unity's Windows player, started by linuxloader.exe): paths from this file's folder (%~dp0).
rem Its launcher is this release's nerf folder, beside linuxloader.exe; its log is nerfwin.log in the game folder.
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Nerf Arcade" > "%~dp0nerf-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0nerf-run.log"
