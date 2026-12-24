@echo off
rem Run the Windows CE image in the Iris emulator. Iris emulates the EE MMU
rem (TLB refill exceptions) that Windows CE needs and PCSX2 lacks.
rem Usage: run-iris.cmd [host|disc|cd|usb]
rem   host  (default) ceboot.elf reads NK.BIN from Iris's host: device (out\ce)
rem   disc  the BIOS boots out\ce\PS2CE.iso through SYSTEM.CNF, as a DVD-R would
rem   cd    the same from out\ce\PS2CE.cue (Mode 2 CD image, as a CD-R would)
rem   usb   ceboot.elf finds nothing on host: and loads NK.BIN from an emulated
rem         USB stick (out\ce\usb.img, made by tools\mkusbimg.py in WSL)
rem   IRIS      path to iris.exe  (default: ..\emulators\iris-dev-096a606\iris.exe)
rem   PS2_BIOS  path to a PS2 BIOS dump (default: the one PCSX2 uses here)
rem The EE output (EE SIO) goes to out\ce\iris.log as "ee_tty" lines.
setlocal
if "%IRIS%"=="" set "IRIS=%~dp0..\emulators\iris-dev-096a606\iris.exe"
if "%PS2_BIOS%"=="" set "PS2_BIOS=C:\Program Files\PCSX2\Sony PlayStation 2 BIOS (E)(v1.6)(2001-10-04)[SCPH30004].bin"
set "MODE=%~1"
if "%MODE%"=="" set MODE=host
if not exist "%IRIS%" goto no_iris
if not exist "%PS2_BIOS%" goto no_bios
if not exist "%~dp0out\ce\NK.BIN" goto no_image
set "LOG=%~dp0out\ce\iris.log"

if /i "%MODE%"=="host" (
    start "" "%IRIS%" -b "%PS2_BIOS%" --mmu --autostart --host-from-elf --log "%LOG%" "%~dp0out\ce\ceboot.elf"
    exit /b 0
)
if /i "%MODE%"=="disc" (
    if not exist "%~dp0out\ce\PS2CE.iso" goto no_disc
    start "" "%IRIS%" -b "%PS2_BIOS%" --mmu --autostart --log "%LOG%" -i "%~dp0out\ce\PS2CE.iso"
    exit /b 0
)
if /i "%MODE%"=="cd" (
    if not exist "%~dp0out\ce\PS2CE.cue" goto no_disc
    start "" "%IRIS%" -b "%PS2_BIOS%" --mmu --autostart --log "%LOG%" -i "%~dp0out\ce\PS2CE.cue"
    exit /b 0
)
if /i "%MODE%"=="usb" (
    wsl.exe -d Ubuntu --cd "%~dp0." -- python3 tools/mkusbimg.py --elf out/ce/ceboot.elf --nk out/ce/NK.BIN --out out/ce/usb.img || exit /b 1
    rem The loader runs from a folder without NK.BIN, so host: has nothing for it.
    if not exist "%~dp0out\ce\usb-test" mkdir "%~dp0out\ce\usb-test"
    copy /y "%~dp0out\ce\ceboot.elf" "%~dp0out\ce\usb-test\ceboot.elf" >nul
    start "" "%IRIS%" -b "%PS2_BIOS%" --mmu --autostart --host-from-elf --usb1 msd --usb1-image "%~dp0out\ce\usb.img" --log "%LOG%" "%~dp0out\ce\usb-test\ceboot.elf"
    exit /b 0
)
echo Unknown mode "%MODE%": use host, disc, cd or usb.
exit /b 1

:no_iris
echo Iris was not found: "%IRIS%". Set IRIS to the path of iris.exe.
exit /b 1

:no_bios
echo PS2 BIOS was not found: "%PS2_BIOS%". Set PS2_BIOS to the path of a BIOS dump.
exit /b 1

:no_image
echo out\ce\NK.BIN is missing: run pb-build.cmd first.
exit /b 1

:no_disc
echo The disc image is missing: pb-build.cmd makes out\ce\PS2CE.iso and PS2CE.bin/.cue.
exit /b 1
