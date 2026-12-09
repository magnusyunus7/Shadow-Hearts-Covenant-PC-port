@echo off
rem Translates vu1-aot-darkbattle.bin (saved with run-nolog2-dump-test.cmd in a battle after the lantern),
rem merges it into claude-vu1v2\s5.cpp (merge.py) and links ps2EntryRunner.vulkan-darkbat.exe (build_darkbat.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
"%~dp0..\claude-vu1v2\aot_gen.exe" dark_only.cpp --jr=8d0,1100 "%~dp0..\vulkan-prototype\game\vu1-aot-darkbattle.bin" 2> gen-dark.log || exit /b 1
py -3.13 -I merge.py || exit /b 1
py -3.13 -I build_darkbat.py
exit /b %ERRORLEVEL%
