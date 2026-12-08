@echo off
rem Builds GS_CPU_BACKEND.obj (patch_sprite.py on claude-gsbattle's backend) and the offline bench
rem gsbench-menu.exe (with claude-shardsplit's GS frontend, the live one).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_sprite.py > build-objs.log 2>&1
if errorlevel 1 (type build-objs.log & exit /b 1)
cl /I"%PROTO%\textured" @"%PROTO%\textured\GS_CPU_BACKEND.rsp" /arch:AVX2 >> build-objs.log 2>&1
if errorlevel 1 (findstr /i "error" build-objs.log & exit /b 1)
call "%~dp0link_bench.cmd" "%~dp0..\claude-shardsplit\GS_FRONTEND.obj" "%~dp0GS_CPU_BACKEND.obj" gsbench-menu
if errorlevel 1 exit /b 1
