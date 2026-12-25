@echo off
rem Ice Age Icebreaker: paths from this file's folder (%~dp0), wherever linuxloader is.
cd /d "%~dp0games\Ice Age Icebreaker"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Ice Age Icebreaker" > "%~dp0ice-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0ice-run.log"
