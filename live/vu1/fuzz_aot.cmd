@echo off
rem fuzz_aot.cmd <first_seed> <seeds> <cases>
rem Emits random programs (fuzzemit.exe = AOT core with no programs), translates them,
rem builds fuzzaot.exe with the translations, and compares it case by case with
rem claude-vufast\fuzzfast.exe (interpreter, fast model) on the same seeds.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "rt=C:\shc\port\ps2xRuntime"
if not exist fuzz_main.obj cl /nologo /c /O2 /MD /EHsc /std:c++20 /I %rt%\include /I %rt%\src\lib\Kernel /I C:\shc\port\ps2xIOP\include /I C:\shc\port\out\dbg\_deps\raylib-src\src fuzz_main.cpp
if errorlevel 1 exit /b 1
if not exist fuzzemit.exe call "%~dp0build_variant.cmd" empty_programs.cpp fuzzemit fuzz_main.obj
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if exist fuzz-programs.bin del fuzz-programs.bin
set /a last=%1+%2-1
set "FUZZ_OPXYZ=1"
set "FUZZ_EMIT=%~dp0fuzz-programs.bin"
for /l %%s in (%1,1,%last%) do "%~dp0fuzzemit.exe" %%s %3 > nul 2>&1
set "FUZZ_EMIT="
"%~dp0aot_gen.exe" fuzz_programs.cpp fuzz-programs.bin 2> fuzz-gen.log
if errorlevel 1 exit /b 1
findstr /c:"translated=" fuzz-gen.log
call "%~dp0build_variant.cmd" fuzz_programs.cpp fuzzaot fuzz_main.obj
if errorlevel 1 exit /b 1
cd /d "%~dp0"
python -I "%~dp0fuzz_compare_aot.py" %1 %2 %3 FUZZ_OPXYZ=1
