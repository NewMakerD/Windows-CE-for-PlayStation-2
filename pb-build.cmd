@echo off
rem Build the Windows CE image in the Windows 2000 VM (Platform Builder 3.0).
rem Usage: pb-build.cmd [full|quick] [project]
rem   default: full build of IESAMPLE (desktop shell); MINKERN = kernel only
set MODE=%1
if "%MODE%"=="" set MODE=full
set PROJECT=%2
if "%PROJECT%"=="" set PROJECT=IESAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\pb_build.ps1" -Mode %MODE% -Project %PROJECT%
