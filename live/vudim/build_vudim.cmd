@echo off
rem Regenerates vu1_aot_programs.cpp (aot_gen) and builds ps2EntryRunner.vulkan-vudim.exe.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
set "g=%~dp0..\vulkan-prototype\game"
"%~dp0..\claude-vuaot\aot_gen.exe" vu1_aot_programs.cpp --jr=8d0,1100 "%g%\domremy-vu1.bin" "%g%\battle-vu1.bin" C:\shc\research\vu1-collapse.bin "%g%\vu1-aot-missing.bin" "%g%\vu1-aot-dim.bin" 2> gen.log || exit /b 1
py -3.11 "%~dp0build_vudim.py"
