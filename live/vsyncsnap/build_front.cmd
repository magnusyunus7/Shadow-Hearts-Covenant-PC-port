@echo off
rem Builds GS_FRONTEND.obj from this folder's GS_FRONTEND.cpp (patch_vsyncsnap.py) with the gsasync2 flags.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "PROTO=%~dp0..\vulkan-prototype"
py -3.13 -I patch_vsyncsnap.py > build-front.log 2>&1
if errorlevel 1 (type build-front.log & exit /b 1)
cl /I"%PROTO%\batched" /I"%PROTO%\include" /I"%PROTO%\game" @GS_FRONTEND.rsp >> build-front.log 2>&1
if errorlevel 1 (findstr /i "error" build-front.log & exit /b 1)
echo built GS_FRONTEND.obj
