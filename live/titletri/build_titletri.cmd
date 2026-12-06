@echo off
rem Links ps2EntryRunner.vulkan-titletri.exe (build_titletri.py). Run build_bench.cmd first.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_titletri.py > build-titletri.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-titletri.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
