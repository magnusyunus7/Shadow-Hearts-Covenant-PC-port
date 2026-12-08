@echo off
rem Builds GS_FRONTEND.obj (patch_present.py on claude-menusprite's frontend) and the offline bench
rem gsbench-present.exe (new frontend + claude-menusprite's backend).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_present.py > build-front.log 2>&1
if errorlevel 1 (type build-front.log & exit /b 1)
copy /y "%~dp0..\claude-menusprite\GS_FRONTEND.rsp" GS_FRONTEND.rsp >nul
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp >> build-front.log 2>&1
if errorlevel 1 (findstr /i "error" build-front.log & exit /b 1)
call "%~dp0link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0..\claude-menusprite\GS_CPU_BACKEND.obj" gsbench-present
if errorlevel 1 exit /b 1
