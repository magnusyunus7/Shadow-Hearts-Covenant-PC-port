@echo off
rem Regenerates the main program with the 0x290f70 entry (if out\ is missing), then builds (build_mainentry.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if not exist out\register_functions.cpp (
  "C:\shc\PS2Recomp\out\tools\ps2xRecomp\Release\ps2_recomp.exe" main_entries.toml > generate.log 2>&1 || exit /b 1
)
py -3.13 -I "%~dp0build_mainentry.py"
