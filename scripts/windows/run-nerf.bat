@echo off
rem Nerf Arcade: copy nerf\Nerf.exe and nerfwin.dll into the game folder first.
"%~dp0games\Nerf Arcade\Nerf.exe" -c "%~dp0linuxloader.ini"
echo exit=%errorlevel% > "%~dp0nerf-run.log"
