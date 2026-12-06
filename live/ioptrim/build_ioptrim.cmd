@echo off
rem Builds the IOP objects (patch_ioptrim.py), ps2EntryRunner.vulkan-ioptrim.exe and run-ioptrim-test.cmd.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_ioptrim.py > build-ioptrim.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-ioptrim.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
