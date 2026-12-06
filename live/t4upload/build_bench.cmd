@echo off
rem Builds GS_CPU_BACKEND.obj from this folder's GS_CPU_BACKEND.cpp (patch_t4upload.py; same flags as
rem the titlesimd object) and gsbench-t4upload.exe (offline GS replay) linked against it and the
rem gsasync2 GS frontend.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_t4upload.py > build-obj.log 2>&1
if errorlevel 1 (type build-obj.log & exit /b 1)
cl /I"%PROTO%\textured" @"%PROTO%\textured\GS_CPU_BACKEND.rsp" /arch:AVX2 >> build-obj.log 2>&1
if errorlevel 1 (type build-obj.log & exit /b 1)
call "%~dp0..\claude-gsasync2\link_bench.cmd" "%~dp0..\claude-gsasync2\GS_FRONTEND.obj" "%~dp0GS_CPU_BACKEND.obj" gsbench-t4upload
if errorlevel 1 exit /b 1
move /y "%~dp0..\claude-gsasync2\gsbench-t4upload.exe" "%~dp0" >nul
move /y "%~dp0..\claude-gsasync2\gsbench-t4upload.map" "%~dp0" >nul
echo built gsbench-t4upload.exe
