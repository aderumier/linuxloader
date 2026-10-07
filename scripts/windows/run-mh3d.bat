@echo off
rem Maximum Heat 3D: paths from this file's folder (%~dp0).
cd /d "%~dp0games\Maximum Heat 3D"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Maximum Heat 3D" a.elf > "%~dp0mh3d-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0mh3d-run.log"
