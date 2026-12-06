@echo off
rem Builds PS2_MEMORY.obj (patch_dmapool.py), ps2EntryRunner.vulkan-dmapool.exe and run-dmapool-test.cmd.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_dmapool.py > build-dmapool.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-dmapool.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
