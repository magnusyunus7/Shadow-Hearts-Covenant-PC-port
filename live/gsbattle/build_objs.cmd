@echo off
rem Builds GS_CPU_BACKEND.obj (patch_clut.py: t4upload backend + clutfast CLUT loads) and GS_FRONTEND.obj
rem (patch_reap.py + patch_foot.py: vsyncsnap frontend + batch reaper + footprint cache), then the offline benches gsbench-gsbattle.exe
rem (both changes) and gsbench-base.exe (vsyncsnap frontend + t4upload backend, the live pair).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_clut.py > build-objs.log 2>&1
if errorlevel 1 (type build-objs.log & exit /b 1)
py -3.13 -I patch_reap.py >> build-objs.log 2>&1
if errorlevel 1 (type build-objs.log & exit /b 1)
py -3.13 -I patch_foot.py >> build-objs.log 2>&1
if errorlevel 1 (type build-objs.log & exit /b 1)
cl /I"%PROTO%\textured" @"%PROTO%\textured\GS_CPU_BACKEND.rsp" /arch:AVX2 >> build-objs.log 2>&1
if errorlevel 1 (findstr /i "error" build-objs.log & exit /b 1)
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp >> build-objs.log 2>&1
if errorlevel 1 (findstr /i "error" build-objs.log & exit /b 1)
call "%~dp0link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0GS_CPU_BACKEND.obj" gsbench-gsbattle
if errorlevel 1 exit /b 1
call "%~dp0link_bench.cmd" "%~dp0..\claude-vsyncsnap\GS_FRONTEND.obj" "%~dp0..\claude-t4upload\GS_CPU_BACKEND.obj" gsbench-base
if errorlevel 1 exit /b 1
