@echo off
rem stage.cmd <name>: rebuilds aot_gen.exe, regenerates <name>.cpp from the five VU1 inputs,
rem builds the replay variant rd<name>.exe and compares it with rdbase.exe (identity + timing).
cd /d "%~dp0"
call "%~dp0build_gen.cmd" > build-gen.log 2>&1 || exit /b 1
cd /d "%~dp0"
set "g=%~dp0..\vulkan-prototype\game"
"%~dp0aot_gen.exe" %1.cpp --jr=8d0,1100 "%g%\domremy-vu1.bin" "%g%\battle-vu1.bin" C:\shc\research\vu1-collapse.bin "%g%\vu1-aot-missing.bin" "%g%\vu1-aot-dim.bin" 2> gen-%1.log || exit /b 1
call "%~dp0build_variant.cmd" %1.cpp rd%1 > build-rd%1.log 2>&1 || exit /b 1
cd /d "%~dp0"
py -3.11 -I compare.py rdbase.exe rd%1.exe
