@echo off
rem Marvel Contest of Champions, debug run: mcoc2.exe with mcoc-debug.ini and the game's own log (MCOC_EB_LOG) copied into
rem mcocwin.log. When the game quits, all the logs are gathered in mcoc-debug\
rem next to this file: send that folder.
setlocal
set "GAME=%~dp0games\Marvel Contest of Champions"
set "OUT=%~dp0mcoc-debug"
set "INI=%~dp0mcoc-debug.ini"
set MCOC_EB_LOG=1
if exist "%OUT%" rd /s /q "%OUT%"
mkdir "%OUT%"
set "LOG=%OUT%\loader.log"
echo %date% %time% > "%LOG%"
ver >> "%LOG%"
echo settings: %INI% >> "%LOG%"
type "%INI%" >> "%LOG%"
echo. >> "%LOG%"
set LL_UNBUFFERED=1
echo --- linuxloader.exe and the game folder >> "%LOG%"
dir "%~dp0linuxloader.exe" >> "%LOG%" 2>&1
dir "%GAME%" >> "%LOG%" 2>&1
attrib "%GAME%\*" >> "%LOG%" 2>&1
rem Old logs out of the way: what is collected afterwards is this run's.
del /f /q "%GAME%\mcocwin.log" "%GAME%\rt_data\unity.log" >> "%LOG%" 2>&1
echo writable> "%GAME%\mcoc-debug-write.txt" 2>> "%LOG%"
if exist "%GAME%\mcoc-debug-write.txt" (echo game folder: writable >> "%LOG%" & del /f /q "%GAME%\mcoc-debug-write.txt") else (echo game folder: NOT WRITABLE >> "%LOG%")
if exist "%GAME%\mcocwin.log" echo mcocwin.log could not be deleted >> "%LOG%"
echo --- run >> "%LOG%"
rem linuxloader.exe starts mcoc\mcoc2.exe, beside it: its log, mcocwin.dll's,
rem goes to mcocwin.log in the game folder.
if not exist "%~dp0mcoc\mcoc2.exe" echo mcoc\mcoc2.exe is missing beside linuxloader.exe >> "%LOG%"
if not exist "%~dp0mcoc\mcocwin.dll" echo mcoc\mcocwin.dll is missing beside linuxloader.exe >> "%LOG%"
"%~dp0linuxloader.exe" -c "%INI%" -g "%GAME%" >> "%LOG%" 2>&1
echo exit=%errorlevel% >> "%LOG%"
copy /y "%GAME%\mcocwin.log" "%OUT%\" >nul 2>&1
copy /y "%GAME%\rt_data\unity.log" "%OUT%\" >nul 2>&1
copy /y "%GAME%\rt_data\gamelog.txt" "%OUT%\" >nul 2>&1
copy /y "%GAME%\rt_data\syslog.txt" "%OUT%\" >nul 2>&1
copy /y "%GAME%\rt_data\unitylog.txt" "%OUT%\" >nul 2>&1
echo Done: the logs are in %OUT%
pause
