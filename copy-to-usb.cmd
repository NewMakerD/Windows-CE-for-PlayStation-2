@echo off
rem Copy the Windows CE image and its loader to a USB stick for a real PS2.
rem Usage: copy-to-usb.cmd E:      (drive letter of a FAT32 stick)
rem Result: E:\PS2CE\ceboot.elf, NK.BIN and (if built) PS2SND.IRX with the
rem Freedoom sample notice. On the PS2 start
rem ceboot.elf from uLaunchELF/wLaunchELF (or from OPL's Apps page).
setlocal
if "%~1"=="" (
    echo Usage: %~nx0 drive:    for example: %~nx0 E:
    exit /b 1
)
set DRIVE=%~1
if not "%DRIVE:~1,1%"==":" set DRIVE=%DRIVE:~0,1%:
if not exist "%DRIVE%\" (
    echo Drive %DRIVE% was not found.
    exit /b 1
)
if not exist "%~dp0out\ce\NK.BIN" (
    echo out\ce\NK.BIN is missing: run pb-build.cmd first.
    exit /b 1
)
if not exist "%~dp0out\ce\ceboot.elf" (
    echo out\ce\ceboot.elf is missing: run build.cmd and pb-build.cmd first.
    exit /b 1
)
if not exist "%DRIVE%\PS2CE" mkdir "%DRIVE%\PS2CE"
copy /y "%~dp0out\ce\ceboot.elf" "%DRIVE%\PS2CE\ceboot.elf" >nul || exit /b 1
copy /y "%~dp0out\ce\NK.BIN" "%DRIVE%\PS2CE\NK.BIN" >nul || exit /b 1
if exist "%~dp0out\ce\PS2SND.IRX" (
    copy /y "%~dp0out\ce\PS2SND.IRX" "%DRIVE%\PS2CE\PS2SND.IRX" >nul || exit /b 1
    copy /y "%~dp0docs\Freedoom-audio-license.txt" "%DRIVE%\PS2CE\FREEDOOM.TXT" >nul
)
echo Copied to %DRIVE%\PS2CE: ceboot.elf, NK.BIN and the sound module if built
endlocal
