@echo off
rem Space Invaders Frenzy: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Space Invaders Frenzy"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Space Invaders Frenzy" > "%~dp0sif-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sif-run.log"
