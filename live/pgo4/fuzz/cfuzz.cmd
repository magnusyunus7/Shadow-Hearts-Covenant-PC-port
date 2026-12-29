@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /MD /EHsc /std:c++20 /IC:\shc\port\ps2xRuntime\include fuzz.cpp /Fe:fuzz.exe
