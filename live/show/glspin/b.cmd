@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0"
cl /nologo /O2 /MD /EHsc /std:c++20 /I C:\shc\port\out\dbg\_deps\raylib-src\src t.cpp /Fe:t.exe /link C:\shc\port\out\dbg\_deps\raylib-build\raylib\Release\raylib.lib opengl32.lib user32.lib gdi32.lib winmm.lib shell32.lib kernel32.lib /FORCE:MULTIPLE | findstr /i "error"
