@echo off
rem Start out\ceboot.elf in PCSX2. NK.BIN must sit next to it in out\,
rem and PCSX2 needs "Host Filesystem" enabled to read it through host:.
start "" "C:\Program Files\PCSX2\pcsx2-qt.exe" -fastboot -nofullscreen -- "%~dp0out\ceboot.elf"
