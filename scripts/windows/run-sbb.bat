@echo off
rem SpongeBob SquarePants Bikini Bottom Bowling: paths from this file's folder (%~dp0).
cd /d "%~dp0games\SpongeBob SquarePants Bikini Bottom Bowling"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\SpongeBob SquarePants Bikini Bottom Bowling" > "%~dp0sbb-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0sbb-run.log"
