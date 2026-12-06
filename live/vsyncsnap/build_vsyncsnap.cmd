@echo off
rem Links ps2EntryRunner.vulkan-vsyncsnap.exe and run-vsyncsnap-test.cmd (build_vsyncsnap.py). Run build_front.cmd first.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_vsyncsnap.py > build-vsyncsnap.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-vsyncsnap.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
