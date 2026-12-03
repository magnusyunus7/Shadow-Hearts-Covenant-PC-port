@echo off
rem Builds vfy_replay.exe (replays PS2X_VU1_AOT_VERIFY mismatch records) with the given programs.
rem   build_vfy.cmd [programs.cpp]   (default vu1_aot_programs.cpp)
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "progs=%~1"
if "%progs%"=="" set "progs=vu1_aot_programs.cpp"
set "rt=C:\shc\port\ps2xRuntime"
cl /nologo /c /O2 /MD /EHsc /std:c++20 /I . /I %rt%\include /I %rt%\src\lib\Kernel /I %rt%\src\lib\vu /I C:\shc\port\ps2xIOP\include /I C:\shc\port\out\dbg\_deps\raylib-src\src vfy_replay.cpp
if errorlevel 1 exit /b 1
call "%~dp0build_variant.cmd" "%progs%" vfy_replay vfy_replay.obj
