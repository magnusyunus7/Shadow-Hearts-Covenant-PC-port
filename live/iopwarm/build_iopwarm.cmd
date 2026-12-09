@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
rem iopwarm.cpp is generated: make_bench.py copies iopfast::exec from claude-iopret's IOP sources.
py -3.11 -I make_bench.py || exit /b 1
cl /nologo /O2 /Ob2 /MD /EHsc /std:c++20 /I..\claude-iopret\src\emulator /I..\claude-iopret\src /IC:\shc\port\ps2xIOP\include /IC:\shc\port\ps2xIOP\src iopwarm.cpp /Fe:iopwarm.exe
exit /b %ERRORLEVEL%
