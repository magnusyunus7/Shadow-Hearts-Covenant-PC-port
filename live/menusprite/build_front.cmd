@echo off
rem Builds GS_FRONTEND.obj (patch_steal.py on claude-shardsplit's frontend) and the offline benches
rem gsbench-steal.exe (new frontend + live backend) and gsbench-both.exe (new frontend + this folder's backend).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_steal.py > build-front.log 2>&1
if errorlevel 1 (type build-front.log & exit /b 1)
copy /y "%~dp0..\claude-shardsplit\GS_FRONTEND.rsp" GS_FRONTEND.rsp >nul
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp >> build-front.log 2>&1
if errorlevel 1 (findstr /i "error" build-front.log & exit /b 1)
call "%~dp0link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0..\claude-gsbattle\GS_CPU_BACKEND.obj" gsbench-steal
if errorlevel 1 exit /b 1
call "%~dp0link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0GS_CPU_BACKEND.obj" gsbench-both
if errorlevel 1 exit /b 1
