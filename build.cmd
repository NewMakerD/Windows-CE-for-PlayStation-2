@echo off
rem Build PS2CE with the ps2sdk installed in WSL Ubuntu.
rem Usage: build.cmd          - build everything into out\
rem        build.cmd clean    - remove build results
pushd "%~dp0"
wsl.exe -d Ubuntu -- bash -lc ". ~/.ps2dev-env.sh && make %*"
set RESULT=%ERRORLEVEL%
popd
exit /b %RESULT%
