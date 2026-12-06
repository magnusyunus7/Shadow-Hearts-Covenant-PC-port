@echo off
rem Regenerates the FIELD overlay with the 58 thunk entries, then compiles and links (build.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if not exist bank\zz_ovl_FIELD_bank.cpp (
  "C:\shc\PS2Recomp\out\tools\ps2xRecomp\Release\ps2_recomp.exe" FIELD.toml > generate.log 2>&1 || exit /b 1
  mkdir bank
  py -3.11 C:\shc\scripts\ovlbank.py out_FIELD FIELD C:\shc\extracted\disc1\FIELD.BIN bank > bank.log 2>&1 || exit /b 1
)
py -3.13 -I "%~dp0build.py"
