@echo off
rem build.cmd [bench-name]: GS_CPU_BACKEND.obj of this folder (claude-boss's file, patch_ringskip.py and patch_ringrows.py applied) and an offline
rem   gsbench with claude-clutring's GS_FRONTEND.obj.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "NAME=%~1"
if "%NAME%"=="" set "NAME=gsbench-ringskip"
set "PROTO=%~dp0..\vulkan-prototype"
cl /I"%PROTO%\textured" @"%PROTO%\textured\GS_CPU_BACKEND.rsp" /arch:AVX2 > build.log 2>&1
if errorlevel 1 (findstr /i "error" build.log & exit /b 1)
call "%~dp0..\claude-gsown\link_bench.cmd" "%~dp0..\claude-clutring\GS_FRONTEND.obj" "%~dp0GS_CPU_BACKEND.obj" %NAME%
move /y "%~dp0..\claude-gsown\%NAME%.*" "%~dp0" >nul
move /y "%~dp0..\claude-gsown\link-%NAME%.log" "%~dp0" >nul
