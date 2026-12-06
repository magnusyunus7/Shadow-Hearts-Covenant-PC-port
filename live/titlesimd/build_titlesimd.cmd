@echo off
rem Links ps2EntryRunner.vulkan-titlesimd.exe and run-titlesimd-test.cmd (build_titlesimd.py). Run build_bench.cmd first.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_titlesimd.py > build-titlesimd.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-titlesimd.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
