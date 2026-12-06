@echo off
rem Builds ps2_vif1_interpreter.obj (patch_vifbulk.py), ps2EntryRunner.vulkan-vifbulk.exe and run-vifbulk-test.cmd.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_vifbulk.py > build-vifbulk.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-vifbulk.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
