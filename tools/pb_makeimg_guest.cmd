@echo off
rem PS2CE: build only the image (makeimg) from the modules in the flat release
rem directory, after tools\r5900fix.py has rewritten their short loops on the
rem host (tools\pb_build.ps1 copies them back first). Runs in the Windows 2000 VM.
rem Usage: pb_makeimg_guest.cmd [project]
setlocal
set PROJECT=%1
if "%PROJECT%"=="" set PROJECT=IESAMPLE
set OUT=C:\ps2ce_out
set LOG=%OUT%\makeimg.log
set DONE=C:\ps2ce_makeimg.done
if exist %DONE% del %DONE%
if not exist %OUT% mkdir %OUT%

set _WINCEROOT=C:\WINCE300
set _FLATRELEASEDIR=C:\WINCE300\PS2REL

echo === PS2CE makeimg of %PROJECT% started %DATE% %TIME% === > %LOG%
call %_WINCEROOT%\PUBLIC\COMMON\OAK\MISC\wince.bat MIPS R4100 CE %PROJECT% PS2 >> %LOG% 2>&1

if exist %_FLATRELEASEDIR%\NK.BIN del %_FLATRELEASEDIR%\NK.BIN
cd /d %_TARGETPLATROOT%
makeimg >> %LOG% 2>&1

if exist %OUT%\NK.BIN del %OUT%\NK.BIN
if exist %_FLATRELEASEDIR%\NK.BIN copy /y %_FLATRELEASEDIR%\NK.BIN %OUT%\NK.BIN > nul
echo === PS2CE makeimg finished %DATE% %TIME% === >> %LOG%
echo done > %DONE%
endlocal
