@echo off
rem Start the Windows CE image (out\ce\NK.BIN) in PCSX2 through ceboot.
rem PCSX2 needs "Host Filesystem" and "EE Console" logging enabled.
start "" "C:\Program Files\PCSX2\pcsx2-qt.exe" -fastboot -nofullscreen -- "%~dp0out\ce\ceboot.elf"
