@echo off
rem Builds this folder's GS_FRONTEND.obj (run patch_gsasync2.py first) with claude-gsfast's flags,
rem then the offline bench gsbench-async2.exe (claude-gstitle backend).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp > build-front.log 2>&1
if errorlevel 1 (findstr /i "error" build-front.log & exit /b 1)
call "%~dp0link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0..\claude-gstitle\GS_CPU_BACKEND.obj" gsbench-async2
