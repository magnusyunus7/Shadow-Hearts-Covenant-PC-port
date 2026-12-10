@echo off
rem Compiles and runs inline_test.cpp (inline.h against ps2_runtime_macros.h).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /EHsc /MD /std:c++20 /W1 /I. /IC:\SHC\PORT\PS2XRUNTIME\INCLUDE /IC:\SHC\PORT\PS2XRUNTIME\SRC\LIB\KERNEL /I"C:\SHC\PORT\OUT\DBG\_DEPS\RAYLIB-SRC\SRC" /IC:\SHC\PORT\PS2XIOP\INCLUDE /I"C:\SHC\PORT\OUT\DBG\_DEPS\IMGUI-SRC" /c inline_test.cpp /Foinline_test.obj > test-build.log 2>&1 || (type test-build.log & exit /b 1)
link /nologo inline_test.obj /OUT:inline_test.exe >> test-build.log 2>&1 || (type test-build.log & exit /b 1)
"%~dp0inline_test.exe"
