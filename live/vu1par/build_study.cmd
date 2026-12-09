@echo off
rem build_study.cmd: study.exe (study_main.cpp + the replay core and the s5 translated programs).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "shcBuild=C:\shc\port\out\dbg"
set "shcRuntime=C:\shc\port\ps2xRuntime"
cl /nologo /c /O2 /MD /EHsc /std:c++20 /arch:AVX2 /I . /I "%shcRuntime%\include" /I "%shcRuntime%\src\lib\Kernel" /I "%shcRuntime%\src\lib\vu" /I "C:\shc\port\ps2xIOP\include" /I "C:\shc\port\ps2xTest\include" /I "%shcBuild%\_deps\raylib-src\src" study_main.cpp || exit /b 1
call "%~dp0build_variant.cmd" s5.cpp study study_main.obj
