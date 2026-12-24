@echo off
rem PS2CE: build the Windows CE 3.0 image for the PS2 platform inside the
rem Windows 2000 VM. tools\pb_build.ps1 copies the platform sources to
rem C:\WINCE300\PLATFORM\PS2 with vmrun first and collects C:\ps2ce_out after.
rem Usage: pb_build_guest.cmd [full|quick] [project]
rem   full    - sysgen + platform + image (first build, OS component changes)
rem   quick   - platform + image only (OAL and driver changes)
rem   project - Platform Builder configuration, IESAMPLE (desktop shell) by default
setlocal
set MODE=%1
if "%MODE%"=="" set MODE=full
set PROJECT=%2
if "%PROJECT%"=="" set PROJECT=IESAMPLE
set OUT=C:\ps2ce_out
set LOG=%OUT%\pb_build.log
set DONE=C:\ps2ce_pb_build.done
if exist %DONE% del %DONE%
if exist %OUT% rmdir /s /q %OUT%
mkdir %OUT%

set _WINCEROOT=C:\WINCE300
set _FLATRELEASEDIR=C:\WINCE300\PS2REL

echo === PS2CE %MODE% build of %PROJECT% started %DATE% %TIME% === > %LOG%

rem Two GWES stubs come unchanged from Platform Builder's CEPC sample platform
rem (Microsoft code, so not in the repository): take them from this install.
set PS2GWE=%_WINCEROOT%\PLATFORM\PS2\GWE
set CEPCGWE=%_WINCEROOT%\PLATFORM\CEPC\GWE
if not exist %PS2GWE%\BATTERY\battery.c copy /y %CEPCGWE%\BATTERY\BATTERY.C %PS2GWE%\BATTERY\battery.c >> %LOG% 2>&1
if not exist %PS2GWE%\NLEDDRV\nleddrv.cpp copy /y %CEPCGWE%\NLEDDRV\NLEDDRV.CPP %PS2GWE%\NLEDDRV\nleddrv.cpp >> %LOG% 2>&1

rem Build environment: MIPS, R4100 library set, the project, PS2 platform.
call %_WINCEROOT%\PUBLIC\COMMON\OAK\MISC\wince.bat MIPS R4100 CE %PROJECT% PS2 >> %LOG% 2>&1

if exist %_WINCEROOT%\build.err del %_WINCEROOT%\build.err
if "%MODE%"=="quick" goto quick

if exist %_FLATRELEASEDIR% rmdir /s /q %_FLATRELEASEDIR%
mkdir %_FLATRELEASEDIR%
cd /d %_PROJECTROOT%
call blddemo -q >> %LOG% 2>&1
if exist %_WINCEROOT%\build.log copy /y %_WINCEROOT%\build.log %OUT%\cebuild.log > nul
goto collect

:quick
cd /d %_TARGETPLATROOT%
build -c >> %LOG% 2>&1
if exist build.err goto collect
call buildrel >> %LOG% 2>&1
makeimg >> %LOG% 2>&1

:collect
echo === build.err === >> %LOG%
if exist %_WINCEROOT%\build.err type %_WINCEROOT%\build.err >> %LOG%
if exist %_TARGETPLATROOT%\build.err type %_TARGETPLATROOT%\build.err >> %LOG%
if exist %_TARGETPLATROOT%\build.log copy /y %_TARGETPLATROOT%\build.log %OUT%\platform_build.log > nul
if exist %_FLATRELEASEDIR%\NK.BIN copy /y %_FLATRELEASEDIR%\NK.BIN %OUT%\NK.BIN > nul
if exist %_FLATRELEASEDIR%\nk.map copy /y %_FLATRELEASEDIR%\nk.map %OUT%\nk.map > nul
echo === PS2CE build finished %DATE% %TIME% === >> %LOG%
echo done > %DONE%
endlocal
