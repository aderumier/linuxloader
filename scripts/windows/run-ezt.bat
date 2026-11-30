@echo off
rem EZ Touch (Shou Zhi Zhi) (IGS): paths from this file's folder (%~dp0).
cd /d "%~dp0games\EZ Touch (Shou Zhi Zhi)"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\EZ Touch (Shou Zhi Zhi)" > "%~dp0ezt-run.log" 2>&1
echo exit=%errorlevel% >> "%~dp0ezt-run.log"
