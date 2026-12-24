@REM PS2CE platform: Sony PlayStation 2 (Emotion Engine, MIPS R5900)
@REM built from the MIPS R4100 library set (software floating point,
@REM 4 KB pages, no MIPS16).

@REM nk.exe = nknodbg.exe: no kernel debugger in the image.
set IMGNODEBUGGER=1
set IMGPROFILER=
@REM No text shell: there is no debug serial input yet.
set IMGNOTXTSHELL=1
