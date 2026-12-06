@echo off
rem Builds ps2EntryRunner.vulkan-speedpack.exe and run-speedpack-test.cmd (build the six experiment folders first).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_speedpack.py > build-speedpack.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-speedpack.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
