@echo off
rem Compiles the 929 unity files of the recompiled game code with nolog.h (about 25 minutes on 8
rem threads), then links ps2EntryRunner.vulkan-nolog.exe over the present build.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
if not exist obj mkdir obj
py -3.13 -I gen.py || exit /b 1
cl @compile.rsp > compile.log 2>&1
if errorlevel 1 (findstr /c:" error " compile.log & exit /b 1)
py -3.13 -I build_nolog.py
exit /b %ERRORLEVEL%
