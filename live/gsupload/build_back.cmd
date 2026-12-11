@echo off
rem Builds GS_CPU_BACKEND.obj (patch_back.py) and gsbench-all.exe (new frontend + new backend).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_back.py > build-back.log 2>&1
if errorlevel 1 (type build-back.log & exit /b 1)
cl /I"%PROTO%\textured" @"%PROTO%\textured\GS_CPU_BACKEND.rsp" /arch:AVX2 >> build-back.log 2>&1
if errorlevel 1 (findstr /i "error" build-back.log & exit /b 1)
py -3.13 -I patch_ring.py > build-front.log 2>&1
if errorlevel 1 (type build-front.log & exit /b 1)
copy /y "%~dp0..\claude-steady\GS_FRONTEND.rsp" GS_FRONTEND.rsp >nul
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp >> build-front.log 2>&1
if errorlevel 1 (findstr /i "error" build-front.log & exit /b 1)
call "%~dp0link_bench.cmd" "%~dp0GS_FRONTEND.obj" "%~dp0GS_CPU_BACKEND.obj" %1
