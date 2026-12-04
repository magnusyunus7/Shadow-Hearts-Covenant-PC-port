@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /EHsc /std:c++20 /D_USE_MATH_DEFINES test_stretch.cpp /Fe:test_stretch.exe > build-test.log 2>&1
if errorlevel 1 (type build-test.log & exit /b 1)
test_stretch.exe
