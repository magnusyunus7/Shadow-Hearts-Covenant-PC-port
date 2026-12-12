@echo off
rem build_bench.cmd [name]: patched GS_FRONTEND.obj and GS_CPU_BACKEND.obj (patch_ownz.py) and an offline
rem   gsbench with them (default name gsbench-ownz).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "NAME=%~1"
if "%NAME%"=="" set "NAME=gsbench-ownz"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.11 -I patch_ownz.py > build.log 2>&1
if errorlevel 1 (type build.log & exit /b 1)
cl /I"%PROTO%\textured" @"%PROTO%\textured\GS_CPU_BACKEND.rsp" /arch:AVX2 >> build.log 2>&1
if errorlevel 1 (findstr /i "error" build.log & exit /b 1)
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp >> build.log 2>&1
if errorlevel 1 (findstr /i "error" build.log & exit /b 1)
call "%~dp0..\claude-gsown\link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0GS_CPU_BACKEND.obj" %NAME%
move /y "%~dp0..\claude-gsown\%NAME%.*" "%~dp0" >nul
move /y "%~dp0..\claude-gsown\link-%NAME%.log" "%~dp0" >nul
