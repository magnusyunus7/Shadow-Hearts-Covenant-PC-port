@echo off
rem Builds GS_FRONTEND.obj (patch_shard.py on claude-gsbattle's frontend) and the offline bench
rem gsbench-shard.exe (with claude-gsbattle's CPU backend, the live one).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_shard.py > build-objs.log 2>&1
if errorlevel 1 (type build-objs.log & exit /b 1)
copy /y "%~dp0..\claude-gsbattle\GS_FRONTEND.rsp" GS_FRONTEND.rsp >nul
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp >> build-objs.log 2>&1
if errorlevel 1 (findstr /i "error" build-objs.log & exit /b 1)
call "%~dp0link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0..\claude-gsbattle\GS_CPU_BACKEND.obj" gsbench-shard
if errorlevel 1 exit /b 1
