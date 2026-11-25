@echo off
rem Minecraft Dungeons Arcade, debug run: the loader's log on (minecraft-debug.ini,
rem [System] DEBUG_MSGS=1) and the game's own output, both in minecraft-debug.log
rem next to this file; the game's log files (pmuser\*.log) are copied there too
rem in minecraft-debug-pmuser\. Send the log and that folder.
setlocal
set "GAME=%~dp0games\Minecraft Dungeons Arcade"
set "LOG=%~dp0minecraft-debug.log"
set "INI=%~dp0minecraft-debug.ini"
set LL64_LOG=1
echo %date% %time% > "%LOG%"
ver >> "%LOG%"
echo settings: %INI% >> "%LOG%"
type "%INI%" >> "%LOG%"
echo. >> "%LOG%"
"%~dp0linuxloader64.exe" -c "%INI%" -g "%GAME%" >> "%LOG%" 2>&1
echo exit=%errorlevel% >> "%LOG%"
if exist "%~dp0minecraft-debug-pmuser" rd /s /q "%~dp0minecraft-debug-pmuser"
mkdir "%~dp0minecraft-debug-pmuser"
xcopy /y /q "%GAME%\pmuser\*.log" "%~dp0minecraft-debug-pmuser\" >nul 2>&1
xcopy /y /q "%GAME%\pmuser\*.txt" "%~dp0minecraft-debug-pmuser\" >nul 2>&1
echo Done: %LOG%
pause
