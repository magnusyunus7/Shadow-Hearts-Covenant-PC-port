@echo off
rem Builds vu_core.obj (patch_kickbulk.py), ps2EntryRunner.vulkan-kickbulk.exe and run-kickbulk-test.cmd.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_kickbulk.py > build-kickbulk.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-kickbulk.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
