@echo off
rem Builds rumble_test.exe (vibration check without the game; same rumble_pad.cpp as the game build).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /EHsc /MD /std:c++20 /Fe:rumble_test.exe rumble_test.cpp rumble_pad.cpp /link user32.lib
