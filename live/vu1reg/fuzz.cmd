@echo off
rem fuzz.cmd <first_seed> <seeds> <cases>: random VU1 programs (fuzzemit.exe), translated by claude-vu1v2's
rem aot_gen.exe (fuzz_old.cpp) and passed through xform_flags/xform_plain/xform_lower (fuzz_new.cpp).
rem fuzz_cmp.py compares, case by case, the interpreter (fuzzold.exe, PS2X_VU1_AOT=0), the old
rem translation (fuzzold.exe) and the new one (fuzznew.exe).
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
if not exist fuzzemit.exe call "%~dp0build_variant.cmd" empty_programs.cpp fuzzemit fuzz_main.obj > build-fuzzemit.log 2>&1
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if exist fuzz-programs.bin del fuzz-programs.bin
set /a last=%1+%2-1
set "FUZZ_OPXYZ=1"
set "FUZZ_EMIT=%~dp0fuzz-programs.bin"
for /l %%s in (%1,1,%last%) do "%~dp0fuzzemit.exe" %%s %3 > nul 2>&1
set "FUZZ_EMIT="
"%~dp0..\claude-vu1v2\aot_gen.exe" fuzz_old.cpp --jr=8d0,1100 fuzz-programs.bin 2> fuzz-gen.log
if errorlevel 1 exit /b 1
findstr /c:"translated=" fuzz-gen.log
py -3.11 -I xform_flags.py fuzz_old.cpp fuzz_f.cpp || exit /b 1
py -3.11 -I xform_plain.py fuzz_f.cpp fuzz_fp.cpp || exit /b 1
py -3.11 -I xform_lower.py fuzz_fp.cpp fuzz_new.cpp || exit /b 1
call "%~dp0build_variant.cmd" fuzz_old.cpp fuzzold fuzz_main.obj > build-fuzzold.log 2>&1 || exit /b 1
cd /d "%~dp0"
call "%~dp0build_variant.cmd" fuzz_new.cpp fuzznew fuzz_main.obj > build-fuzznew.log 2>&1 || exit /b 1
cd /d "%~dp0"
py -3.11 -I fuzz_cmp.py %1 %2 %3
