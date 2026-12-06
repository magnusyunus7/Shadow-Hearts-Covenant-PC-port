@echo off
rem Builds ps2EntryRunner.vulkan-t4upload.exe and run-t4upload-test.cmd.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_t4upload.py > build-t4upload.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-t4upload.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
